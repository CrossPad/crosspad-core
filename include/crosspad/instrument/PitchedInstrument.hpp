// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file PitchedInstrument.hpp
 * @brief Varispeed sample engine: every pad plays one recorded zone transposed.
 *
 * A generator IAudioNode. Voices read their zone with a 32.32 fixed-point
 * phase and 4-point cubic Hermite interpolation, so the per-sample cost is
 * O(1) and 16+ voices fit the 64-frame block the RT task allows. Duration
 * scales with pitch, as on any classic sampler.
 *
 * Threading: three tasks touch this object. The audio RT task calls mix(); the
 * event-bus task calls noteOn()/noteOff(); the kit-load worker swaps the bank.
 * The worker brackets its work in beginMutation()/endMutation(), which shuts
 * the note path off, and holds the RT task out with the render gate for the
 * same window. installBank() is that whole sequence, and is what a platform
 * should call; the pieces are public because a port may need to drive them
 * one at a time (an unload, say).
 *
 * mix() allocates nothing and takes no lock. A sounding voice is the render's
 * alone: the others only move its state on (Held, Released, ...), and take its
 * slot over once the render is not in it.
 *
 * Every block also lands in scopeTap() as a mono sum, for a waveform view.
 */

#include "crosspad/audio/IAudioNode.hpp"
#include "crosspad/audio/NoteQueue.hpp"
#include "crosspad/audio/ScopeTap.hpp"
#include "crosspad/dsp/AudioKernels.hpp"
#include "crosspad/instrument/SampleBank.hpp"
#include "crosspad/kit/KitInfo.hpp"
#include "crosspad/pad/PadMeters.hpp"

#include <atomic>
#include <cstdint>
#include <vector>

namespace crosspad {

struct InstrumentParams {
    /// Voices that may sound at once, clamped to PitchedInstrument::kMaxSounding.
    uint8_t maxVoices = 24;
    float attackMs = 2.0f;
    float releaseMs = 150.0f;
};

class PitchedInstrument : public IAudioNode {
public:
    /// Voice slots. Not the polyphony: see kFadeSlots.
    static constexpr uint8_t kMaxVoices = 32;

    /**
     * @brief Slots held back from the polyphony for voices being stolen.
     *
     * A stolen voice does not stop, it fades over kStealFadeMs — and it does
     * that in the slot it already occupies, because the phase, envelope and
     * gains it is fading are in there. So the note that stole it needs a
     * *different* slot, and InstrumentParams::maxVoices is clamped to
     * kMaxVoices - kFadeSlots to guarantee one. Four is the depth at which a
     * burst of steals inside a single kStealFadeMs fade stops finding free
     * slots at the full polyphony; past that the oldest fade is cut short
     * instead. Under a voice cap (setVoiceCap()) every slot above it is free
     * for fades.
     */
    static constexpr uint8_t kFadeSlots = 4;

    /// Highest polyphony maxVoices can ask for, once the fade slots are kept back.
    static constexpr uint8_t kMaxSounding = kMaxVoices - kFadeSlots;

    /**
     * @brief Fade applied to a stolen voice, in milliseconds.
     *
     * Long enough that cutting a loud sustain is inaudible -- 5 ms is a
     * quarter period of a 50 Hz note, where 2 ms was a cut of a low one --
     * short enough that the fading voice is gone before the next steal wants
     * its slot. A hard cut at an arbitrary phase is a click at full scale —
     * the one artefact a sampler cannot hide. A fade still renders: it is
     * ~3.5 blocks of one more voice at 64 frames, 44.1 kHz.
     */
    static constexpr float kStealFadeMs = 5.0f;

    static constexpr uint8_t kPads = 16;

    PitchedInstrument();

    /// Publish a bank to the audio thread. nullptr silences the engine.
    void setBank(SampleBank* bank);
    SampleBank* bank() const { return bank_.load(std::memory_order_acquire); }

    /// Applies @p p, its maxVoices clamped to kMaxSounding and to voiceCap().
    void setParams(const InstrumentParams& p);
    void setPadMix(uint8_t pad, int volume, int pan);
    /// Each pad's peak as this engine renders it, while enabled (Pad Mixer).
    PadMeters& padMeters() { return meters_; }

    /**
     * @brief The platform's ceiling on maxVoices: what one render pass has
     *        room for, whatever a kit or an editor asks.
     *
     * Every setParams() clamps to it -- a kit load and the kit editor's
     * Attack/Release/Voices alike -- so no path can raise the polyphony past
     * it. Takes effect at the next setParams(). Clamped to 1..kMaxSounding;
     * kMaxSounding (no ceiling) until set.
     */
    void setVoiceCap(uint8_t cap);
    uint8_t voiceCap() const { return voiceCap_.load(std::memory_order_relaxed); }

    /// The polyphony in force: the last setParams()'s, capped.
    uint8_t maxVoices() const { return maxVoices_.load(std::memory_order_relaxed); }

    /**
     * @brief The render is over its budget: hold the polyphony where it is.
     *
     * Raised by the platform while its audio task's average pass is close to
     * a block. Until it is lowered, a note takes the place of a voice that
     * sounds -- stolen as at the cap, a release tail first -- instead of
     * adding one. The cap is a guess at the budget; this is the budget
     * measured, with whatever else the pass is carrying.
     */
    void setOverloaded(bool on) { overloaded_.store(on, std::memory_order_relaxed); }
    bool overloaded() const { return overloaded_.load(std::memory_order_relaxed); }

    /**
     * @brief Close the note path so the loader can retire the current bank.
     *
     * Between these two calls noteOn() and noteOff() do nothing, so no voice
     * can take a fresh reference into the bank that is about to be freed.
     * Re-entrancy is not supported: one mutator at a time.
     */
    void beginMutation();
    void endMutation();

    /**
     * @brief Hold the RT task out of the engine until gateExit().
     *
     * A flag, not a lock: mix() never blocks, it simply contributes nothing
     * while the gate is held. That is what makes freeing the previous bank on
     * the loader thread safe.
     *
     * **True only when the RT task was observed outside mix()** — that
     * observation is the whole safety argument for freeing what the gate
     * protects. On false the gate is still held (gateExit() is still owed),
     * but the renderer never answered, so nothing it could still be reading
     * may be released.
     *
     * @param maxSpins how many times to look before giving up.
     * @param yield    called between looks; null busy-spins. On FreeRTOS pass
     *                 a one-tick delay — one 64-frame block is 1.45 ms at
     *                 44.1 kHz, so ten ticks is two orders of magnitude of
     *                 slack, and past that the RT task is not running at all.
     * Never call from the audio thread.
     */
    bool gateEnter(uint32_t maxSpins, void (*yield)());
    void gateExit();

    /**
     * @brief Swap in a new bank: gate, mutate, publish, let the renderer back.
     *
     * gate -> beginMutation -> allNotesOff -> setBank -> setParams ->
     * setPadMix -> endMutation -> gateExit.
     *
     * @param padMixFrom kit whose per-pad volume/pan to apply; null keeps the
     *        current mix.
     * @param safeToFree receives what gateEnter() answered. **The returned
     *        bank may only be freed when it is true**; on false the renderer
     *        never acknowledged the gate and may still hold the old PCM, so a
     *        leak is the correct trade against a use-after-free under a live
     *        render. May be null if the caller does not intend to free.
     * @return the bank that was installed before, or nullptr if there was none.
     */
    SampleBank* installBank(SampleBank* bank, const InstrumentParams& p,
                            const KitInfo* padMixFrom, uint32_t maxSpins,
                            void (*yield)(), bool* safeToFree);

    /// @param pad grid position the note came from, for its volume/pan. Any
    ///        value >= kPads means "not from the grid" (MIDI in) and takes the
    ///        unattenuated, centred mix.
    /**
     * @brief Change a zone's root and loop in the bank that is playing.
     *
     * The kit editor's spinboxes: no PCM is read, allocated or rebuilt, so a
     * loop point can move while the kit is loaded. The write is bracketed the
     * way installBank() brackets a swap — gate, mutate, silence, write, let
     * everyone back — because a voice reads the loop bounds every block.
     * Notes started after it return use the new loop.
     *
     * Nothing is changed unless everything is accepted: there must be a bank,
     * @p zoneIdx must name one of its zones, @p rootMidi must be a real MIDI
     * note, and the loop must satisfy SampleBank::loopValid() for that zone's
     * length (a loop with `loopEnd <= loopStart` turns the loop off).
     *
     * @param maxSpins,yield as in gateEnter(). Nothing is freed here, so a
     *        renderer that never answers is not fatal — the notes are already
     *        silenced.
     * @param loopXfade,start as in SampleBank::editZone(); left out, the
     *        zone keeps its own.
     * @return false when anything above was rejected.
     */
    bool editZone(uint8_t zoneIdx, float rootMidi, uint32_t loopStart, uint32_t loopEnd,
                  uint32_t maxSpins, void (*yield)(),
                  uint32_t loopXfade = SampleBank::kKeepXfade,
                  uint32_t start = SampleBank::kKeepStart);

    void noteOn(uint8_t midiNote, uint8_t velocity, uint8_t pad);
    void noteOff(uint8_t midiNote);
    void allNotesOff();

    /// Notes go through @p q from here on, and mix() plays each at its frame
    /// (NoteTime). Before the first of them; without one they begin with the
    /// next block.
    void setNoteQueue(NoteQueue* q) { queue_ = q; }   // none where CROSSPAD_NOTE_TIME is 0

    // ── IAudioNode ──
    const char* name() const override { return "Pitched"; }
    bool isGenerator() const override { return true; }
    void onPrepare(uint32_t maxFrames, uint32_t sampleRate) override;
    void mix(float* out, uint32_t frames) override;
    /// Gated, or no voice rendered, in the last mix() (IAudioNode).
    bool lastMixSilent() const override { return lastSilent_; }

    /**
     * @brief The engine's own output, mono, as a UI thread can read it.
     *
     * Written once per mix() — including the all-zero blocks between notes, so
     * a view decays to a flat line instead of freezing on the last waveform
     * that happened to be loud. Pre-pan and pre-master: this is what the
     * instrument produced, not what came out of the mixer.
     */
    ScopeTap& scopeTap() { return scopeTap_; }
    const ScopeTap& scopeTap() const { return scopeTap_; }

    /**
     * @brief Fundamental of the most recent note that actually started a voice.
     *
     * 440 * 2^((note - 69) / 12); 0 before any note. A view sizes its window
     * from this, so a note that was dropped (no bank, mutation in flight) must
     * not move it — the window would then describe a wave that is not there.
     */
    float lastNoteHz() const { return lastNoteHz_.load(std::memory_order_relaxed); }

    // ── telemetry ──

    /// Slots that still render — the fading ones included.
    uint8_t activeVoices() const;

    /// Voices that count against maxVoices: everything but the fades.
    uint8_t soundingVoices() const;

    uint32_t stealCount() const { return steals_.load(std::memory_order_relaxed); }
    /// The steals setOverloaded() forced below the cap (part of stealCount()).
    uint32_t shedCount() const { return sheds_.load(std::memory_order_relaxed); }
    void resetStats() {
        steals_.store(0, std::memory_order_relaxed);
        sheds_.store(0, std::memory_order_relaxed);
    }

private:
    /// In the order a voice goes through them. Anyone may move one on; the
    /// render answers at its next block.
    enum class VoiceState : uint8_t {
        Free,       ///< silent; the render may still be in the block that ended it
        Claimed,    ///< being written by noteOn()
        Held,
        Released,   ///< over releaseMs
        /// The cap dropped below it: as Released, but out of the count (the
        /// next note has its place) and never picked to be stolen again.
        Capped,
        /// Its place went to another note: gone within kStealFadeMs, else as Capped.
        Stolen,
    };
    static bool sounds(VoiceState s) { return s == VoiceState::Held || s == VoiceState::Released; }

    struct Voice {
        const Zone* zone = nullptr;
        std::atomic<uint32_t> order{0};   ///< allocation sequence, for oldest-first stealing
        uint64_t phase = 0;        ///< 32.32 position inside the zone
        uint64_t inc = 0;          ///< 32.32 samples per output frame
        float env = 0.0f;
        float attackStep = 0.0f;   ///< 0 means "no attack ramp"
        float releaseStep = 0.0f;
        float gain = 0.0f;         ///< velocity * pad volume, before the envelope
        float gainL = 0.0f;
        float gainR = 0.0f;
        std::atomic<uint8_t> note{0};
        uint8_t pad = 0xFF;        ///< the pad that played it; 0xFF none (a MIDI note)
        /// What is above belongs to noteOn() while Claimed, to the render from Held on.
        std::atomic<VoiceState> state{VoiceState::Free};
        VoiceState answered = VoiceState::Held;   ///< the state releaseStep is for
    };

    /// Move @p v on to @p to, unless it ended or went further meanwhile.
    static void ask(Voice& v, VoiceState to);
    /// Slot @p i, which was in state @p was, for noteOn() to write. False while the render is in it.
    bool claim(uint8_t i, VoiceState was);
    /// No noteOn() is under way any more (they hold a Zone); looks as gateEnter() does.
    bool notesLeft(uint32_t maxSpins, void (*yield)()) const;
    /// A slot for a new note, claimed; steals one at the cap. -1: none to be had.
    int findVoiceSlot();
    void startVoice(uint8_t midiNote, uint8_t velocity, uint8_t pad);
    enum class NoteOp : uint8_t { On, Off, AllOff };
    /// By the note queue; without one, or when it is full, at once.
    void give(NoteOp op, uint8_t midiNote, uint8_t velocity, uint8_t pad);
    void play(const NoteEvent& e);
    void freeAll();
    void release(uint8_t midiNote);
    /// False once the voice has ended.
    bool renderVoice(Voice& v, VoiceState state, uint32_t frames);
    /// mix() minus the render gate — everything the audio thread actually does.
    void renderBlock(float* out, uint32_t frames);
    /// Push the block's mono sum to the tap. @p silent zeroes it first, for
    /// the paths that produced no audio at all.
    void publishScope(uint32_t frames, bool silent);

    std::atomic<SampleBank*> bank_{nullptr};
    std::atomic<bool> mutating_{false};
    std::atomic<bool> gated_{false};
    std::atomic<bool> rendering_{false};
    /// The voice slot the render is in; kMaxVoices: none. With Voice::state it
    /// decides, both sequentially consistent, who may write a slot (claim()).
    std::atomic<uint8_t> rendered_{kMaxVoices};
    std::atomic<uint32_t> notesInFlight_{0};
    std::atomic<uint8_t> maxVoices_{24};
    std::atomic<uint8_t> voiceCap_{kMaxSounding};
    std::atomic<bool> overloaded_{false};
    bool lastSilent_ = true;   ///< render thread: the last mix() rendered no voice
    std::atomic<float> attackMs_{2.0f};
    std::atomic<float> releaseMs_{150.0f};
    std::atomic<int16_t> padVolume_[kPads];
    std::atomic<int16_t> padPan_[kPads];
    std::atomic<uint32_t> steals_{0};
    std::atomic<uint32_t> sheds_{0};
    std::atomic<float> lastNoteHz_{0.0f};

    Voice voices_[kMaxVoices];
    std::atomic<uint32_t> nextOrder_{1};

    uint32_t sampleRate_ = 44100;
    uint32_t maxFrames_ = 0;
    std::vector<float> scratch_;   ///< per-voice mono render
    std::vector<float> monoSum_;   ///< block sum of every voice, for the tap
    NoteQueue* queue() const { return kNoteTime ? queue_ : nullptr; }
    NoteQueue* queue_ = nullptr;
    PadMeters meters_;
    ScopeTap scopeTap_;
};

} // namespace crosspad
