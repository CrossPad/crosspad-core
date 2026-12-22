// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/instrument/PitchedInstrument.hpp"
#include "crosspad/dsp/DspMath.hpp"

#include <algorithm>
#include <cmath>

/* Set-up, a kit's take and the reports run on a worker or a verb, never in the
 * render; the board builds this file for speed (-O2) for the render's sake.
 * GCC's `cold` builds these for size and changes nothing about what they do. */
#if defined(__GNUC__)
#define CROSSPAD_COLD __attribute__((cold))
#else
#define CROSSPAD_COLD
#endif

namespace crosspad {

namespace {

constexpr float kInt16Norm = 1.0f / 32768.0f;
constexpr uint64_t kOne = 1ull << 32;              // 32.32 unity
constexpr float kFracNorm = 1.0f / 4294967296.0f;  // low 32 bits of a phase -> [0, 1)
constexpr float kMsToSeconds = 0.001f;
constexpr float kVelocityFullScale = 127.0f;
/// Pad volume and pan are stored as the kit writes them: 0..100 and -100..+100.
constexpr int kPadVolumeMax = 100;
constexpr int kPadPanMax = 100;
/// Mix a note that did not come from the grid at full volume, dead centre.
constexpr int kUngriddedVolume = kPadVolumeMax;
constexpr int kUngriddedPan = 0;
/// Range a zone root may be edited to, in (fractional) MIDI notes.
constexpr float kMinRootMidi = 0.0f;
constexpr float kMaxRootMidi = 127.0f;
/// Equal-tempered pitch: A4 = 440 Hz sits at MIDI note 69.
constexpr float kA4Hz = 440.0f;
constexpr float kA4Note = 69.0f;
constexpr float kSemitonesPerOctave = 12.0f;

float noteToHz(uint8_t midiNote) {
    return kA4Hz * std::pow(2.0f, (static_cast<float>(midiNote) - kA4Note) / kSemitonesPerOctave);
}

int16_t tapAt(const Zone& z, int64_t i) {
    if (i < 0 || i >= static_cast<int64_t>(z.length)) return 0;
    return z.pcm[i];
}

inline float hermite4(float y0, float y1, float y2, float y3, float f) {
    const float c1 = 0.5f * (y2 - y0);
    const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * f + c2) * f + c1) * f + y1;
}

/// Cubic Hermite (Catmull-Rom) over four int16 taps, bounds-checked. Used
/// only at the edges; the render loop reads the interior taps directly.
float hermite(const Zone& z, int64_t i, float f) {
    return hermite4(tapAt(z, i - 1), tapAt(z, i), tapAt(z, i + 1), tapAt(z, i + 2), f);
}

int clampInt(int v, int lo, int hi) { return (v < lo) ? lo : (v > hi ? hi : v); }

} // namespace

PitchedInstrument::PitchedInstrument() {
    for (uint8_t p = 0; p < kPads; ++p) {
        padVolume_[p].store(kPadVolumeMax, std::memory_order_relaxed);
        padPan_[p].store(0, std::memory_order_relaxed);
    }
}

void PitchedInstrument::beginMutation() {
    mutating_.store(true, std::memory_order_seq_cst);
}

void PitchedInstrument::endMutation() {
    mutating_.store(false, std::memory_order_seq_cst);
}

bool PitchedInstrument::gateEnter(uint32_t maxSpins, void (*yield)()) {
    gated_.store(true, std::memory_order_seq_cst);
    for (uint32_t i = 0; i < maxSpins; ++i) {
        if (!rendering_.load(std::memory_order_seq_cst)) return true;
        if (yield) yield();
    }
    // One last look after the final yield, so maxSpins == 0 still answers for
    // the common case: a renderer that was never in mix() to begin with.
    // The gate stays held either way — dropping it would let the renderer back
    // in while the caller is still swapping. The caller is told whether the
    // renderer was seen to leave, which is what decides whether the old bank
    // can go.
    return !rendering_.load(std::memory_order_seq_cst);
}

bool PitchedInstrument::notesLeft(uint32_t maxSpins, void (*yield)()) const {
    for (uint32_t i = 0; i < maxSpins && notesInFlight_.load(std::memory_order_seq_cst) != 0; ++i) {
        if (yield) yield();
    }
    return notesInFlight_.load(std::memory_order_seq_cst) == 0;
}

void PitchedInstrument::gateExit() {
    gated_.store(false, std::memory_order_seq_cst);
}

CROSSPAD_COLD SampleBank* PitchedInstrument::installBank(SampleBank* bank, const InstrumentParams& p,
                                           const KitInfo* padMixFrom, uint32_t maxSpins,
                                           void (*yield)(), bool* safeToFree) {
    // The gate is the whole safety argument for freeing the returned bank.
    // While it is held the RT task contributes silence without touching the
    // engine, so by the time setBank() has published the new pointer nobody is
    // inside a render that could still be reading the previous bank's PCM. The
    // mutation flag closes the other door: noteOn/noteOff arrive from the
    // event task, which the gate does not stop. One that came before the flag
    // is waited for, or it would put a voice of the freed bank among the new.
    const bool renderQuiet = gateEnter(maxSpins, yield);
    SampleBank* old = bank_.load(std::memory_order_acquire);

    beginMutation();
    const bool notesQuiet = notesLeft(maxSpins, yield);
    allNotesOff();
    setBank(bank);
    setParams(p);
    if (padMixFrom) {
        for (uint8_t pad = 0; pad < kPads && pad < KIT_PADS; ++pad) {
            setPadMix(pad, padMixFrom->pads[pad].volume, padMixFrom->pads[pad].pan);
        }
    }
    endMutation();
    gateExit();

    if (safeToFree) *safeToFree = renderQuiet && notesQuiet;
    return old;
}

CROSSPAD_COLD bool PitchedInstrument::editZone(uint8_t zoneIdx, float rootMidi, uint32_t loopStart,
                                 uint32_t loopEnd, uint32_t maxSpins, void (*yield)(),
                                 uint32_t loopXfade, uint32_t start) {
    // Everything is checked before anything moves: a rejected edit must leave
    // the zone exactly as the renderer already knows it.
    SampleBank* bank = bank_.load(std::memory_order_acquire);
    if (!bank || zoneIdx >= bank->zoneCount()) return false;
    if (std::isnan(rootMidi) || rootMidi < kMinRootMidi || rootMidi > kMaxRootMidi) return false;
    if (!SampleBank::loopValid(bank->zone(zoneIdx).length, loopStart, loopEnd)) return false;

    // The same bracket installBank() uses, for the same reason: a voice reads
    // the loop bounds every block. Nothing is freed here, so gateEnter()'s
    // answer carries no decision — the notes are silenced either way.
    gateEnter(maxSpins, yield);
    beginMutation();
    notesLeft(maxSpins, yield);
    allNotesOff();
    const bool ok = bank->editZone(zoneIdx, rootMidi, loopStart, loopEnd, loopXfade, start);
    endMutation();
    gateExit();
    return ok;
}

CROSSPAD_COLD void PitchedInstrument::setBank(SampleBank* bank) {
    allNotesOff();   // they play zones of the old one
    bank_.store(bank, std::memory_order_release);
}

CROSSPAD_COLD void PitchedInstrument::setVoiceCap(uint8_t cap) {
    voiceCap_.store(static_cast<uint8_t>(clampInt(cap, 1, kMaxSounding)), std::memory_order_relaxed);
}

CROSSPAD_COLD void PitchedInstrument::setParams(const InstrumentParams& p) {
    uint8_t mv = p.maxVoices;
    if (mv == 0) mv = 1;
    if (mv > kMaxSounding) mv = kMaxSounding;
    const uint8_t cap = voiceCap_.load(std::memory_order_relaxed);
    if (mv > cap) mv = cap;
    maxVoices_.store(mv, std::memory_order_relaxed);
    attackMs_.store(p.attackMs < 0.0f ? 0.0f : p.attackMs, std::memory_order_relaxed);
    const float rel = p.releaseMs < 0.0f ? 0.0f : p.releaseMs;
    releaseMs_.store(rel, std::memory_order_relaxed);

    // Lowering the cap has to retire what is now over it. Oldest first, the
    // order a steal would pick, but through the normal release: this is a
    // parameter change, not a note fighting for a slot. Retiring is what makes
    // the loop terminate — a retired voice stops counting as sounding.
    for (;;) {
        uint8_t sounding = 0;
        int oldest = -1;
        uint32_t oldestOrder = 0;
        for (uint8_t i = 0; i < kMaxVoices; ++i) {
            if (!sounds(voices_[i].state.load(std::memory_order_acquire))) continue;
            const uint32_t order = voices_[i].order.load(std::memory_order_relaxed);
            ++sounding;
            if (oldest < 0 || order < oldestOrder) {
                oldest = i;
                oldestOrder = order;
            }
        }
        if (sounding <= mv || oldest < 0) break;
        ask(voices_[oldest], VoiceState::Capped);
    }
}

void PitchedInstrument::setPadMix(uint8_t pad, int volume, int pan) {
    if (pad >= kPads) return;
    padVolume_[pad].store(static_cast<int16_t>(clampInt(volume, 0, kPadVolumeMax)),
                          std::memory_order_relaxed);
    padPan_[pad].store(static_cast<int16_t>(clampInt(pan, -kPadPanMax, kPadPanMax)),
                       std::memory_order_relaxed);
}

void PitchedInstrument::ask(Voice& v, VoiceState to) {
    VoiceState s = v.state.load(std::memory_order_relaxed);
    while (s >= VoiceState::Held && s < to
           && !v.state.compare_exchange_weak(s, to, std::memory_order_relaxed)) {}
}

bool PitchedInstrument::claim(uint8_t i, VoiceState was) {
    std::atomic<VoiceState>& state = voices_[i].state;
    if (!state.compare_exchange_strong(was, VoiceState::Claimed, std::memory_order_seq_cst)) return false;
    // The render says which slot it is in before it looks at the slot's state:
    // either it sees the claim and passes, or it is seen here.
    if (rendered_.load(std::memory_order_seq_cst) != i) return true;
    VoiceState mine = VoiceState::Claimed;   // or Free: it ended meanwhile
    state.compare_exchange_strong(mine, was, std::memory_order_relaxed);
    return false;
}

int PitchedInstrument::findVoiceSlot() {
    const uint8_t maxV = maxVoices_.load(std::memory_order_relaxed);
    const bool overloaded = overloaded_.load(std::memory_order_relaxed);

    // How many voices count against the cap, and which of them gives way: one
    // already in its release before a held one -- taking a held note out of a
    // chord is the steal anyone hears, a tail on its way out mostly is not --
    // and the oldest of those. The rank is the allocation order with the top
    // bit set for a held note: the lowest rank gives way.
    constexpr uint32_t kHeldRank = 1u << 31;
    uint8_t sounding = 0;
    bool anyFree = false;
    int victim = -1;
    uint32_t victimRank = 0;
    for (uint8_t i = 0; i < kMaxVoices; ++i) {
        const VoiceState s = voices_[i].state.load(std::memory_order_acquire);
        if (s == VoiceState::Free) anyFree = true;
        if (!sounds(s)) continue;
        ++sounding;
        const uint32_t order = voices_[i].order.load(std::memory_order_relaxed);
        const uint32_t rank = s == VoiceState::Released ? order : (order | kHeldRank);
        if (victim < 0 || rank < victimRank) {
            victim = i;
            victimRank = rank;
        }
    }
    // Over budget, a note may not add a voice: it takes one's place.
    const bool shed = overloaded && sounding > 0 && sounding < maxV;
    if (sounding >= maxV || shed || !anyFree) {
        // The chosen voice gives way. It keeps its own slot and fades there,
        // so the new note takes a free one — kFadeSlots exist so that there
        // is one.
        if (victim >= 0) ask(voices_[victim], VoiceState::Stolen);
        steals_.fetch_add(1, std::memory_order_relaxed);
        if (shed) sheds_.fetch_add(1, std::memory_order_relaxed);
    }

    // The render holds one slot at a time, so a claim it refuses is made good
    // by the next slot, or by the next look.
    for (int look = 0; look < 3; ++look) {
        for (uint8_t i = 0; i < kMaxVoices; ++i) {
            if (voices_[i].state.load(std::memory_order_relaxed) == VoiceState::Free
                && claim(i, VoiceState::Free)) return i;
        }
        // Steals arriving faster than kStealFadeMs can retire them: every slot
        // is busy and the only thing left to take is a fade in progress.
        // Cutting the oldest of those is a click on a voice that is already
        // most of the way down, still better than dropping the note.
        const uint8_t busy = rendered_.load(std::memory_order_relaxed);
        int oldest = -1;
        VoiceState oldestState = VoiceState::Free;
        uint32_t oldestOrder = 0;
        for (uint8_t i = 0; i < kMaxVoices; ++i) {
            const VoiceState s = voices_[i].state.load(std::memory_order_acquire);
            if (s < VoiceState::Capped || i == busy) continue;
            const uint32_t order = voices_[i].order.load(std::memory_order_relaxed);
            if (oldest < 0 || order < oldestOrder) {
                oldest = i;
                oldestState = s;
                oldestOrder = order;
            }
        }
        if (oldest >= 0 && claim(static_cast<uint8_t>(oldest), oldestState)) return oldest;
    }
    return -1;
}

void PitchedInstrument::give(NoteOp op, uint8_t midiNote, uint8_t velocity, uint8_t pad) {
    NoteEvent e;
    e.op = static_cast<uint8_t>(op);
    e.note = midiNote;
    e.velocity = velocity;
    e.pad = pad;
    if (NoteQueue* q = queue()) {
        e.at = NoteTime::frame();
        if (q->push(e, midiNote)) return;
    }
    play(e);
}

void PitchedInstrument::noteOn(uint8_t midiNote, uint8_t velocity, uint8_t pad) {
    give(NoteOp::On, midiNote, velocity, pad);
}

void PitchedInstrument::noteOff(uint8_t midiNote) { give(NoteOp::Off, midiNote, 0, 0); }

void PitchedInstrument::allNotesOff() {
    freeAll();
    if (queue()) give(NoteOp::AllOff, 0, 0, 0);   // and what is still on its way
}

void PitchedInstrument::play(const NoteEvent& e) {
    if (e.op == static_cast<uint8_t>(NoteOp::AllOff)) return freeAll();
    if (e.op == static_cast<uint8_t>(NoteOp::Off)) {
        if (!mutating_.load(std::memory_order_seq_cst)) release(e.note);
        return;
    }
    // Counted before the flag is read, both sequentially consistent: a loader
    // that raised the flag and then finds no note in flight knows none is
    // about to put a zone of the bank it replaces among the voices.
    notesInFlight_.fetch_add(1, std::memory_order_seq_cst);
    if (!mutating_.load(std::memory_order_seq_cst)) startVoice(e.note, e.velocity, e.pad);
    notesInFlight_.fetch_sub(1, std::memory_order_seq_cst);
}

void PitchedInstrument::startVoice(uint8_t midiNote, uint8_t velocity, uint8_t pad) {
    SampleBank* bank = bank_.load(std::memory_order_acquire);
    if (!bank) return;
    const Zone* z = bank->nearestZone(static_cast<float>(midiNote));
    if (!z || !z->pcm || z->length == 0) return;

    // Retrigger: the sounding voice on this note releases rather than cuts.
    release(midiNote);

    const int slot = findVoiceSlot();
    if (slot < 0) return;
    Voice& v = voices_[slot];

    const double semis = static_cast<double>(midiNote) - z->rootMidi;
    const double ratio = std::pow(2.0, semis / 12.0) * static_cast<double>(z->rate);
    v.zone = z;
    v.phase = static_cast<uint64_t>(z->start) * kOne;
    v.inc = static_cast<uint64_t>(ratio * static_cast<double>(kOne) + 0.5);
    if (v.inc == 0) v.inc = 1;
    v.order.store(nextOrder_.fetch_add(1, std::memory_order_relaxed), std::memory_order_relaxed);
    v.note.store(midiNote, std::memory_order_relaxed);
    v.pad = (pad < kPads) ? pad : 0xFF;
    v.answered = VoiceState::Held;

    const int vol = (pad < kPads) ? padVolume_[pad].load(std::memory_order_relaxed)
                                  : kUngriddedVolume;
    const int pan = (pad < kPads) ? padPan_[pad].load(std::memory_order_relaxed)
                                  : kUngriddedPan;
    v.gain = (static_cast<float>(velocity) / kVelocityFullScale)
           * (static_cast<float>(vol) / static_cast<float>(kPadVolumeMax))
           * z->gain;

    // Equal-power pan: the pan range maps onto a quarter turn, so -100 is hard
    // left, +100 hard right and centre is -3 dB on both.
    const float theta = static_cast<float>(pan + kPadPanMax)
                      / static_cast<float>(2 * kPadPanMax)
                      * (static_cast<float>(kPi) * 0.5f);
    v.gainL = std::cos(theta);
    v.gainR = std::sin(theta);

    const float atk = attackMs_.load(std::memory_order_relaxed);
    const float atkSamples = atk * static_cast<float>(sampleRate_) * kMsToSeconds;
    if (atkSamples >= 1.0f) {
        v.env = 0.0f;
        v.attackStep = 1.0f / atkSamples;
    } else {
        v.env = 1.0f;
        v.attackStep = 0.0f;
    }

    // The voice is the render's from here, with everything written above.
    v.state.store(VoiceState::Held, std::memory_order_release);

    lastNoteHz_.store(noteToHz(midiNote), std::memory_order_relaxed);
}

void PitchedInstrument::release(uint8_t midiNote) {
    for (uint8_t i = 0; i < kMaxVoices; ++i) {
        Voice& v = voices_[i];
        if (v.state.load(std::memory_order_acquire) == VoiceState::Held
            && v.note.load(std::memory_order_relaxed) == midiNote) {
            ask(v, VoiceState::Released);
        }
    }
}

void PitchedInstrument::freeAll() {
    for (uint8_t i = 0; i < kMaxVoices; ++i) {
        VoiceState s = voices_[i].state.load(std::memory_order_relaxed);
        while (s >= VoiceState::Held
               && !voices_[i].state.compare_exchange_weak(s, VoiceState::Free, std::memory_order_relaxed)) {}
    }
}

CROSSPAD_COLD void PitchedInstrument::onPrepare(uint32_t maxFrames, uint32_t sampleRate) {
    maxFrames_ = maxFrames;
    if (sampleRate > 0) sampleRate_ = sampleRate;
    scratch_.assign(maxFrames, 0.0f);
    monoSum_.assign(maxFrames, 0.0f);
    scopeTap_.setSampleRate(sampleRate_);
}

bool PitchedInstrument::renderVoice(Voice& v, VoiceState state, uint32_t frames) {
    const Zone& z = *v.zone;
    const bool releasing = state > VoiceState::Held;
    if (state != v.answered) {
        v.answered = state;
        const float ms = state == VoiceState::Stolen ? kStealFadeMs : releaseMs_.load(std::memory_order_relaxed);
        const float samples = ms * static_cast<float>(sampleRate_) * kMsToSeconds;
        // Below one sample there is no ramp to run: the step is the whole
        // envelope and the voice is gone on the next frame it renders.
        v.releaseStep = (samples >= 1.0f) ? (v.env / samples) : v.env;
    }
    const bool looping = (z.loopEnd > z.loopStart);
    const uint64_t loopStartQ = static_cast<uint64_t>(z.loopStart) * kOne;
    const uint64_t loopSpanQ = looping
        ? (static_cast<uint64_t>(z.loopEnd - z.loopStart) * kOne) : 0;
    float* dst = scratch_.data();

    // The loop's crossfade (Zone::loopXfade): from xfFrom to the loop end the
    // voice fades out while the same stretch one loop span earlier -- the one
    // that leads into loopStart -- fades in. The bank keeps it inside the loop
    // and after sample 0, so the second read never leaves the PCM.
    const uint32_t xf = looping ? z.loopXfade : 0;
    const int64_t xfFrom = static_cast<int64_t>(z.loopEnd) - static_cast<int64_t>(xf);
    const int64_t span = static_cast<int64_t>(z.loopEnd) - static_cast<int64_t>(z.loopStart);
    const float xfInv = xf ? 1.0f / static_cast<float>(xf) : 0.0f;

    // Taps i-1..i+2 are in range for 1 <= i <= length-3; the loop takes the
    // unchecked read there (four loads, no branches) and the bounds-checked
    // hermite() only on the first and last samples. Measured on the S3: the
    // checked version cost 72 us per voice per 64-frame block.
    const int64_t lastFast = static_cast<int64_t>(z.length) - 3;
    const int16_t* pcm = z.pcm;
    const float scale = kInt16Norm * v.gain;

    for (uint32_t n = 0; n < frames; ++n) {
        const int64_t i = static_cast<int64_t>(v.phase >> 32);
        const float frac = static_cast<float>(static_cast<uint32_t>(v.phase))
                         * kFracNorm;
        float y;
        if (i >= 1 && i <= lastFast) {
            const int16_t* t = pcm + i - 1;
            y = hermite4(t[0], t[1], t[2], t[3], frac);
        } else {
            y = hermite(z, i, frac);
        }
        if (xf && i >= xfFrom) {
            // Equal power, so two stretches that do not move together do not
            // dip in the middle: 1.5t - 0.5t^3 is sin(t pi/2) to within
            // 0.25 dB, for three multiplies a curve.
            const float t = (static_cast<float>(i - xfFrom) + frac) * xfInv;
            const float u = 1.0f - t;
            const float in = t * (1.5f - 0.5f * t * t);
            const float out = u * (1.5f - 0.5f * u * u);
            const int64_t j = i - span;
            float y2;
            if (j >= 1 && j <= lastFast) {
                const int16_t* t2 = pcm + j - 1;
                y2 = hermite4(t2[0], t2[1], t2[2], t2[3], frac);
            } else {
                y2 = hermite(z, j, frac);
            }
            y = y * out + y2 * in;
        }
        dst[n] = y * scale * v.env;

        // envelope
        bool ended = false;
        if (releasing) {
            v.env -= v.releaseStep;
            ended = v.env <= 0.0f;
        } else if (v.attackStep > 0.0f && v.env < 1.0f) {
            v.env += v.attackStep;
            if (v.env > 1.0f) v.env = 1.0f;
        }

        v.phase += v.inc;
        if (looping) {
            // Modulo, not repeated subtraction: SampleBank rejects loops under
            // four samples, but a legal short loop played far above its root
            // still wraps many times per frame, and the subtract loop cost is
            // linear in that count.
            if (v.phase >= loopStartQ + loopSpanQ) {
                v.phase = loopStartQ + (v.phase - loopStartQ) % loopSpanQ;
            }
        } else if ((v.phase >> 32) + 1 >= static_cast<uint64_t>(z.length)) {
            ended = true;
        }
        if (ended) {
            std::fill(dst + n + 1, dst + frames, 0.0f);
            return false;
        }
    }
    return true;
}

void PitchedInstrument::mix(float* out, uint32_t frames) {
    // Publish "inside the engine" before reading the gate, so a mutator
    // cannot conclude the renderer is out while it is on its way in. Both
    // stores happen even on the early returns below — the flag has to be
    // honest about every path through mix(), not just the one that renders.
    rendering_.store(true, std::memory_order_seq_cst);
    lastSilent_ = true;
    const bool gated = gated_.load(std::memory_order_seq_cst);
    auto part = [&](uint32_t from, uint32_t n) {
        // A gated block still happened, and it was silent. Say so, or the view
        // would hold the last waveform for the whole kit swap.
        if (gated) publishScope(n, true);
        else renderBlock(out + static_cast<size_t>(from) * 2, n);   // publishes its own mono sum
    };
    if (NoteQueue* q = queue()) {
        q->render(RenderClock::main().blockAt(), frames, part, [this](const NoteEvent& e) { play(e); });
    } else {
        part(0, frames);
    }
    rendering_.store(false, std::memory_order_seq_cst);
}

void PitchedInstrument::publishScope(uint32_t frames, bool silent) {
    if (!scopeTap_.enabled() || monoSum_.empty() || frames == 0) return;
    if (frames > maxFrames_) frames = maxFrames_;
    if (silent) std::fill(monoSum_.begin(), monoSum_.begin() + frames, 0.0f);
    scopeTap_.write(monoSum_.data(), frames);
}

void PitchedInstrument::renderBlock(float* out, uint32_t frames) {
    if (!out || frames == 0) return;
    if (maxFrames_ == 0 || scratch_.empty()) return;
    if (frames > maxFrames_) frames = maxFrames_;

    // The scope sum is built only while a live view consumes it. `out` is the
    // mixer's bus and already carries whatever ran before this node.
    const bool captureScope = scopeTap_.enabled();
    float* mono = captureScope ? monoSum_.data() : nullptr;
    if (captureScope) std::fill(mono, mono + frames, 0.0f);
    const bool metering = meters_.enabled();

    if (bank_.load(std::memory_order_acquire)) {
        for (uint8_t i = 0; i < kMaxVoices; ++i) {
            Voice& v = voices_[i];
            rendered_.store(i, std::memory_order_seq_cst);   // before the look: claim()
            const VoiceState state = v.state.load(std::memory_order_seq_cst);
            if (state < VoiceState::Held) continue;
            const bool goesOn = renderVoice(v, state, frames);
            lastSilent_ = false;
            if (captureScope) {
                for (uint32_t n = 0; n < frames; ++n) mono[n] += scratch_[n];
            }
            if (metering) {
                float peak = 0.0f;
                for (uint32_t n = 0; n < frames; ++n) peak = dsp::maxOf(peak, std::fabs(scratch_[n]));
                meters_.note(v.pad, peak * dsp::maxOf(v.gainL, v.gainR));
            }
            dsp::macPanned(out, scratch_.data(), frames, v.gainL, v.gainR);
            if (!goesOn) v.state.store(VoiceState::Free, std::memory_order_release);
        }
        rendered_.store(kMaxVoices, std::memory_order_release);
    }

    if (captureScope) publishScope(frames, false);
}

uint8_t PitchedInstrument::activeVoices() const {
    uint8_t n = 0;
    for (uint8_t i = 0; i < kMaxVoices; ++i) {
        if (voices_[i].state.load(std::memory_order_relaxed) >= VoiceState::Held) ++n;
    }
    return n;
}

uint8_t PitchedInstrument::soundingVoices() const {
    uint8_t n = 0;
    for (uint8_t i = 0; i < kMaxVoices; ++i) {
        if (sounds(voices_[i].state.load(std::memory_order_relaxed))) ++n;
    }
    return n;
}

} // namespace crosspad
