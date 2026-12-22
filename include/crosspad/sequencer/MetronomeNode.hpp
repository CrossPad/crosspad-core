// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "crosspad/audio/IAudioNode.hpp"
#include "crosspad/audio/NoteTime.hpp"
#include "crosspad/sequencer/SequencerTypes.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>

namespace crosspad {

/// The metronome, and the clock everything else in the sequencer reads.
///
/// Counting in the render rather than on a timer is the whole point: the click
/// a player hears and the grid a recording is quantised to are then the same
/// number of samples, so they cannot drift apart. A timer-driven click is a few
/// milliseconds late at random, which is exactly the error a musician hears.
///
/// With a lead (setLead()) the clock runs that far ahead of what is heard: the
/// sequencer reads leadPosition() and names the frame each note sounds at
/// (NoteTime), and they are on the click to the sample. Everything else reads
/// what is heard. Without one the two are the same.
///
/// RT-safe by construction -- no allocation, no locks, parameters through
/// atomics -- because mix() runs on the audio thread.
class MetronomeNode : public IAudioNode {
public:
    const char* name() const override { return "Click"; }
    bool isGenerator() const override { return true; }

    void onPrepare(uint32_t /*maxFrames*/, uint32_t sampleRate) override {
        sampleRate_ = sampleRate ? sampleRate : 48000;
        recompute();
    }
    void onSampleRateChange(uint32_t newSr) override {
        sampleRate_ = newSr ? newSr : 48000;
        recompute();
    }

    // ── Settings ──────────────────────────────────────────────────────────
    void setBpm(float bpm) {
        if (bpm < SequencerLimits::MIN_BPM) bpm = SequencerLimits::MIN_BPM;
        if (bpm > SequencerLimits::MAX_BPM) bpm = SequencerLimits::MAX_BPM;
        bpm_.store(bpm, std::memory_order_relaxed);
        recompute();
    }
    float bpm() const { return bpm_.load(std::memory_order_relaxed); }

    /// Beats in a bar, and with barCount() the length the sequencer loops over.
    void setBeatsPerBar(uint8_t b) { beatsPerBar_.store(b ? b : 4, std::memory_order_relaxed); }
    uint8_t beatsPerBar() const { return beatsPerBar_.load(std::memory_order_relaxed); }

    void setBarCount(uint8_t bars) { barCount_.store(bars ? bars : 1, std::memory_order_relaxed); }
    uint8_t barCount() const { return barCount_.load(std::memory_order_relaxed); }

    /// Audible or silent. The clock runs either way -- a player counting a bar
    /// in their head still wants the recording to land on the grid.
    void setAudible(bool on) { audible_.store(on, std::memory_order_relaxed); }
    bool audible() const { return audible_.load(std::memory_order_relaxed); }

    void setLevel(float v) { level_.store(v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v), std::memory_order_relaxed); }
    float level() const { return level_.load(std::memory_order_relaxed); }

    /// Clicks a beat: 1 quarters, 2 eighths, 4 sixteenths; anything else is
    /// 1. The beats keep their clicks, the ones between are quieter
    /// (kSubdivisionGain), so the beat still reads. A count-in is subdivided
    /// too. The grid a take is quantised to is not touched.
    void setDivision(uint8_t d) {
        division_.store((d == 2 || d == 4) ? d : 1, std::memory_order_relaxed);
    }
    uint8_t division() const { return division_.load(std::memory_order_relaxed); }
    static constexpr float kSubdivisionGain = 0.5f;

    /// What the click sounds like: the sine tick, a wood block (higher, drier,
    /// with an inharmonic partial), or a closed hat (a burst of noise, the
    /// one louder than the other beats instead of higher).
    void setSound(ClickSound s) {
        sound_.store((uint8_t)(s < ClickSound::Count ? s : ClickSound::Click), std::memory_order_relaxed);
    }
    ClickSound sound() const { return (ClickSound)sound_.load(std::memory_order_relaxed); }
    /// A hat's beats against its one.
    static constexpr float kHatBeatGain = 0.6f;

    // ── Transport ─────────────────────────────────────────────────────────
    //
    // Only mix() writes the position and the count-in. Every transport call
    // posts where the clock should be and mix() takes it at the next block
    // start: a call that wrote the position itself would be overwritten by a
    // block already in flight, which stores its own position when it ends.

    /// How far ahead of the heard position the clock runs, from the next start
    /// or move on. Not on the audio thread.
    void setLead(uint32_t frames) {
        if (!kNoteTime) return;
        frames = std::min(frames, kMaxLead);
        std::lock_guard<std::mutex> lock(cmdMutex_);
        if (frames && !past_) past_ = std::make_unique<Span[]>(kSpans);
        leadAsked_.store(frames, std::memory_order_release);
    }

    void start() { startAt(0); }
    /// Start already @p pos samples into the loop: for a transport that is
    /// not the loop's own, such as a song timeline the pattern is laid on.
    /// Returns where in the loop that is: by then the clock may have moved on.
    uint32_t startAt(uint32_t pos) {
        const uint32_t loop = loopSamples();
        pos = loop ? pos % loop : 0;
        post(pos, 0);
        running_.store(true, std::memory_order_release);
        fireHook(true);
        return pos;
    }
    /// Start with @p beats of count-in: the click counts them -- audible even
    /// when the click is off, that is what a count-in is for -- while the
    /// position stays at zero, and the loop's beat one is the sample right
    /// after the last of them. Done in the render rather than by whoever asked,
    /// so the hand-over lands on the sample, not on the next poll. The
    /// transport hook hears this start from takeCountInEnded(), at beat one.
    /// @p pos is where the loop starts after it, as for startAt().
    uint32_t startCountIn(uint8_t beats, uint32_t pos = 0) {
        countInEnded_.store(false, std::memory_order_relaxed);
        const uint32_t loop = loopSamples();
        pos = loop ? pos % loop : 0;
        post(pos, samplesPerBeat_ * beats);
        running_.store(true, std::memory_order_release);
        return pos;
    }
    /// True once, from the task that polls the sequencer, after a count-in
    /// has handed over (the lead's); tells the transport hook then, so MIDI Start goes out
    /// with beat one and never from the audio thread.
    bool takeCountInEnded() {
        if (!countInEnded_.exchange(false, std::memory_order_acq_rel)) return false;
        fireHook(true);
        return true;
    }
    /// Told on every start (at beat one for a count-in) and on stop(), not on
    /// resume(), from the caller's task: the MIDI clock sends Start/Stop at the
    /// moment the click itself moves.
    using TransportHook = void (*)(bool running, void * ctx);
    void setTransportHook(TransportHook fn, void * ctx) {
        hookCtx_ = ctx;
        hook_.store(fn, std::memory_order_release);
    }
    /// MIDI Continue: run on from where the click stopped, without counting in.
    void resume() {
        post(positionSamples(), 0);
        running_.store(true, std::memory_order_release);
    }
    void stop() {
        running_.store(false, std::memory_order_release);
        fireHook(false);
    }
    bool running() const { return running_.load(std::memory_order_acquire); }

    void resetPosition() { post(0, 0); }

    bool countingIn() const { return running() && countInSamples() > 0; }
    /// Samples of count-in still to play, 0 when not counting in: how far
    /// before beat one a hit made now is.
    uint32_t countInSamplesLeft() const { return running() ? countInSamples() : 0; }
    /// ... of the lead: what the sequencer goes by.
    bool leadCountingIn() const {
        return running() && (pending() ? cmdCountIn_ : leadCountIn_).load(std::memory_order_relaxed) > 0;
    }
    /// Beats still to count, 0 once the loop is running: 4, 3, 2, 1.
    uint8_t countInBeatsLeft() const {
        if (!running()) return 0;
        const uint32_t spb = samplesPerBeat_ ? samplesPerBeat_ : 1;
        return (uint8_t)((countInSamples() + spb - 1) / spb);
    }

    // ── Where we are, for the UI and the recorder ─────────────────────────

    /// Samples since start, wrapped at the loop length. The recorder turns this
    /// into a grid position; the UI turns it into a moving bar.
    ///
    /// Always inside the loop. A loop made shorter under the playhead
    /// (setBarCount(), a faster tempo) leaves the stored position past the new
    /// end until the next block; that block plays on from the same beat of
    /// the shorter loop, and a reader that comes first is told that place too
    /// -- handed the stale one, the sequencer's poll took the whole pattern
    /// for the stretch just played.
    uint32_t positionSamples() const {
        return inLoop(pending() ? cmdPos_.load(std::memory_order_relaxed)
                                : posSamples_.load(std::memory_order_relaxed),
                      loopSamples());
    }
    /// The position the clock itself is at, and in @p heardAt the frame of the
    /// render it will be heard at.
    uint32_t leadPosition(uint32_t& heardAt) const {
        if (pending()) {
            heardAt = !kNoteTime ? 0 : RenderClock::main().blockAt() + leadAsked_.load(std::memory_order_relaxed);
            return inLoop(cmdPos_.load(std::memory_order_relaxed), loopSamples());
        }
        uint32_t pos;
        whole([&] {
            pos = leadPos_.load(std::memory_order_relaxed);
            heardAt = leadHeardAt_.load(std::memory_order_relaxed);
        });
        return inLoop(pos, loopSamples());
    }
    uint32_t leadPosition() const { uint32_t at; return leadPosition(at); }
    /// The lead in force.
    uint32_t lead() const { return kNoteTime ? lead_.load(std::memory_order_relaxed) : 0; }

    /// Where the note this thread is dealing with falls (NoteTime): with a
    /// render that keeps time to the sample, else to the block.
    struct Stamp { uint32_t early, pos, elapsed; };
    Stamp stamp() const {
        if (!kNoteTime) return {countInSamplesLeft(), positionSamples(), elapsedSamples()};
        Stamp s;
        uint32_t at;
        whole([&] {
            s = {countInSamplesLeft(), positionSamples(), elapsedSamples()};
            at = posAt_.load(std::memory_order_relaxed);
        });
        if (!running() || waits_.load(std::memory_order_relaxed) || !RenderClock::main().runs()) return s;
        const int32_t on = static_cast<int32_t>(NoteTime::frame() - at);
        if (on <= 0 || on > static_cast<int32_t>(sampleRate_)) return s;
        const uint32_t in = std::min<uint32_t>(on, s.early);
        s.early -= in;
        s.pos = inLoop(s.pos + (on - in), loopSamples());
        s.elapsed += on;
        return s;
    }

    /// Samples rendered while running, count-in included. Never wraps at the
    /// loop and never resets on a start: only a difference of two readings
    /// means anything -- how long a pad was held, however many loops that took.
    uint32_t elapsedSamples() const { return elapsed_.load(std::memory_order_relaxed); }
    /// The grid, in samples. The sequencer quantises against this exact number
    /// so a take cannot land on a grid the click does not play.
    uint32_t samplesPerBeat() const { return samplesPerBeat_; }
    uint32_t loopSamples() const {
        return samplesPerBeat_ * beatsPerBar() * barCount();
    }
    /// Frames from where the clock is to the next bar line, 0 on one. While
    /// counting in, the frames left of it: beat one follows the count-in.
    /// What a launch quantised to the bar waits for (SamplerEngine::setBarClock).
    uint32_t framesToBar() const {
        const uint32_t waits = waits_.load(std::memory_order_relaxed);
        if (countingIn()) return waits + countInSamples();
        const uint32_t bar = barSamples();
        if (!bar) return waits;
        return waits + (bar - positionSamples() % bar) % bar;
    }
    uint32_t barSamples() const { return samplesPerBeat_ * beatsPerBar(); }
    uint8_t currentBeat() const {
        const uint32_t spb = samplesPerBeat_ ? samplesPerBeat_ : 1;
        return (uint8_t)((positionSamples() / spb) % beatsPerBar());
    }
    uint8_t currentBar() const {
        const uint32_t spb = samplesPerBeat_ ? samplesPerBeat_ : 1;
        const uint32_t beat = positionSamples() / spb;
        return (uint8_t)((beat / beatsPerBar()) % barCount());
    }

    void mix(float* out, uint32_t frames) override {
        if (!running_.load(std::memory_order_acquire)) return;
        Span now;
        now.pos = leadPos_.load(std::memory_order_relaxed);
        now.cin = leadCountIn_.load(std::memory_order_relaxed);
        takeCommand(now.pos, now.cin, frames);
        now.spb      = samplesPerBeat_ ? samplesPerBeat_ : 1;
        now.loop     = loopSamples() ? loopSamples() : now.spb;
        now.bpb      = beatsPerBar();
        now.cinTotal = countInTotal_;
        /* The loop got shorter since the last block (or since the position
         * was posted): on from the same beat of what is left, which is what
         * positionSamples() has been answering in the meantime. */
        now.pos = inLoop(now.pos, now.loop);
        const uint32_t blockAt = kNoteTime ? RenderClock::main().blockAt() : 0;
        const uint32_t lead = this->lead();
        advance(now, frames, blockAt + lead + frames);

        if (lead) {
            /* Heard is what the clock was at that many blocks ago. */
            past_[spanAt_ % kSpans] = now;
            const uint32_t back = lead / frames;
            const uint32_t have = spanAt_++ - spanFrom_;
            if (have < back) {
                waits_.store((back - have - 1) * frames, std::memory_order_relaxed);
                return;
            }
            now = past_[(spanAt_ - 1 - back) % kSpans];
        }
        play(now, out, frames, blockAt + frames);
    }

private:
    /// Where the clock stands at the start of a block, and what it counts by.
    struct Span { uint32_t pos, cin, cinTotal, spb, loop; uint8_t bpb; };
    static constexpr uint32_t kMaxLead = 8192;
    static constexpr uint32_t kSpans   = 257;      ///< kMaxLead in blocks of 32, and this one

    /// Render: what belongs together, written so that whole() reads it so.
    template <class Write>
    void together(Write write) {
        if (!kNoteTime) return write();
        version_.fetch_add(1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        write();
        version_.fetch_add(1, std::memory_order_release);
    }
    template <class Read>
    void whole(Read read) const {
        if (!kNoteTime) return read();
        for (;;) {
            const uint32_t v = version_.load(std::memory_order_acquire);
            read();
            std::atomic_thread_fence(std::memory_order_acquire);
            if (!(v & 1u) && v == version_.load(std::memory_order_relaxed)) return;
        }
    }

    /// The lead's own step over the block.
    void advance(const Span& from, uint32_t frames, uint32_t heardAt) {
        const uint32_t counted = std::min(from.cin, frames);
        const uint32_t pos = (from.pos + (frames - counted)) % from.loop;
        together([&] {
            leadPos_.store(pos, std::memory_order_relaxed);
            leadHeardAt_.store(heardAt, std::memory_order_relaxed);
        });
        leadCountIn_.store(from.cin - counted, std::memory_order_relaxed);
        if (from.cin && from.cin == counted) countInEnded_.store(true, std::memory_order_release);
    }

    void play(const Span& from, float* out, uint32_t frames, uint32_t endsAt) {
        const uint32_t spb = from.spb, loop = from.loop, cinTotal = from.cinTotal;
        uint32_t pos = from.pos, cin = from.cin;
        const bool aud = audible_.load(std::memory_order_relaxed);
        const float lvl = level_.load(std::memory_order_relaxed);
        const uint32_t div = division_.load(std::memory_order_relaxed);
        const ClickSound snd = sound();

        for (uint32_t i = 0; i < frames; ++i) {
            /* Counting in, the pre-roll has its own position and the loop's
             * stays at zero until the last pre-roll sample is out. */
            const bool counting = cin > 0;
            const uint32_t at = counting ? cinTotal - cin : pos;
            /* A beat starts exactly where the sample index crosses it, so the
             * click is placed to the sample and never rounded to a block. */
            const uint32_t inBeat = at % spb;
            if (inBeat == 0) {
                clickLeft_ = clickSamples_;
                /* Bar one is a fifth up, which is what makes a count-in
                 * countable without watching the screen. */
                const bool downbeat = ((at / spb) % from.bpb) == 0;
                step_ = pitch(snd, downbeat) * 6.2831853f / (float)sampleRate_;
                phase_ = 0.0f;
                gain_ = (snd == ClickSound::Hat && !downbeat) ? kHatBeatGain : 1.0f;
            } else if (div > 1 && (inBeat * div) % spb < div) {
                /* The first sample of a subdivision: inBeat * div has just
                 * passed a whole beat's samples. Never a tick a few samples
                 * before the beat when the beat does not divide evenly. */
                clickLeft_ = clickSamples_;
                step_ = pitch(snd, false) * 6.2831853f / (float)sampleRate_;
                phase_ = 0.0f;
                gain_ = kSubdivisionGain * (snd == ClickSound::Hat ? kHatBeatGain : 1.0f);
            }
            if (clickLeft_ && (aud || counting)) {
                /* Decaying sine: short enough to read as a tick, shaped so it
                 * does not click at the edges of its own envelope. The wood
                 * block dies faster and the hat is noise, differenced so its
                 * weight sits up high where a hat's does. */
                const float env = (float)clickLeft_ / (float)clickSamples_;
                float s;
                if (snd == ClickSound::Wood) {
                    const float e2 = env * env;
                    s = (std::sin(phase_) + 0.4f * std::sin(phase_ * 2.76f)) * e2 * e2 * e2 * 0.8f;
                } else if (snd == ClickSound::Hat) {
                    noise_ ^= noise_ << 13;
                    noise_ ^= noise_ >> 17;
                    noise_ ^= noise_ << 5;
                    const float n = (float)(int32_t)noise_ * (1.0f / 2147483648.0f);
                    s = (n - lastNoise_) * 0.5f * env * env * env;
                    lastNoise_ = n;
                } else {
                    s = std::sin(phase_) * env * env;
                }
                s *= lvl * gain_;
                out[i * 2 + 0] += s;
                out[i * 2 + 1] += s;
                phase_ += step_;
            }
            if (clickLeft_) --clickLeft_;
            if (counting) --cin;
            else if (++pos >= loop) pos = 0;
        }
        together([&] {
            countInLeft_.store(cin, std::memory_order_relaxed);
            posSamples_.store(pos, std::memory_order_relaxed);
            posAt_.store(endsAt, std::memory_order_relaxed);
            elapsed_.store(elapsed_.load(std::memory_order_relaxed) + frames, std::memory_order_relaxed);
        });
    }

    /* A seqlock: writers serialise on cmdMutex_ (never taken by mix()) and
     * leave cmdSeq_ odd while the fields are half written; mix() takes a
     * command only from an even, unchanged sequence number. */
    void post(uint32_t pos, uint32_t countIn) {
        std::lock_guard<std::mutex> lock(cmdMutex_);
        const uint32_t seq = cmdSeq_.load(std::memory_order_relaxed);
        cmdSeq_.store(seq + 1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        cmdPos_.store(pos, std::memory_order_relaxed);
        cmdCountIn_.store(countIn, std::memory_order_relaxed);
        cmdSeq_.store(seq + 2, std::memory_order_release);
    }
    static uint32_t inLoop(uint32_t pos, uint32_t loop) {
        return (loop && pos >= loop) ? pos % loop : pos;
    }
    bool pending() const {
        return cmdSeq_.load(std::memory_order_acquire) != appliedSeq_.load(std::memory_order_acquire);
    }
    uint32_t countInSamples() const {
        return pending() ? cmdCountIn_.load(std::memory_order_relaxed)
                         : countInLeft_.load(std::memory_order_relaxed);
    }
    void takeCommand(uint32_t& pos, uint32_t& cin, uint32_t frames) {
        const uint32_t seq = cmdSeq_.load(std::memory_order_acquire);
        if ((seq & 1u) || seq == appliedSeq_.load(std::memory_order_relaxed)) return;
        const uint32_t p = cmdPos_.load(std::memory_order_relaxed);
        const uint32_t c = cmdCountIn_.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (cmdSeq_.load(std::memory_order_relaxed) != seq) return;   // rewritten meanwhile: next block
        pos = p;
        cin = c;
        countInTotal_ = c;
        /* Whole blocks, as many as the ring of them holds. */
        const uint32_t blocks = !kNoteTime ? 0 : std::min((leadAsked_.load(std::memory_order_acquire) + frames - 1) / frames, kSpans - 1);
        lead_.store(blocks * frames, std::memory_order_relaxed);
        waits_.store(blocks * frames, std::memory_order_relaxed);
        spanFrom_ = spanAt_;
        /* Before the command reads as applied: until this block ends, readers
         * would otherwise see the position from before the move. */
        posSamples_.store(p, std::memory_order_relaxed);
        countInLeft_.store(c, std::memory_order_relaxed);
        leadPos_.store(p, std::memory_order_relaxed);
        leadCountIn_.store(c, std::memory_order_relaxed);
        clickLeft_ = 0;
        phase_ = 0.0f;
        appliedSeq_.store(seq, std::memory_order_release);
    }
    /// The tone of a click: the one a fifth up, as the sine always had it.
    static float pitch(ClickSound s, bool downbeat) {
        if (s == ClickSound::Wood) return downbeat ? 2000.0f : 1500.0f;
        return downbeat ? 1500.0f : 1000.0f;
    }
    void fireHook(bool running) {
        if (auto h = hook_.load(std::memory_order_acquire)) h(running, hookCtx_);
    }

    void recompute() {
        const float b = bpm_.load(std::memory_order_relaxed);
        samplesPerBeat_ = (uint32_t)((float)sampleRate_ * 60.0f / (b > 0.0f ? b : 120.0f));
        if (!samplesPerBeat_) samplesPerBeat_ = 1;
        clickSamples_ = sampleRate_ / 50;      // 20 ms
    }

    uint32_t sampleRate_     = 48000;
    uint32_t samplesPerBeat_ = 24000;
    uint32_t clickSamples_   = 960;
    uint32_t clickLeft_      = 0;
    float    phase_          = 0.0f;
    float    step_           = 0.0f;
    float    gain_           = 1.0f;   // of the click sounding: a beat's, or a subdivision's
    uint32_t noise_          = 0x9E3779B9u;   // the hat's xorshift state
    float    lastNoise_      = 0.0f;

    std::atomic<float>    bpm_{120.0f};
    std::atomic<float>    level_{0.35f};
    std::atomic<uint8_t>  division_{1};
    std::atomic<uint8_t>  sound_{0};   // ClickSound
    std::atomic<uint8_t>  beatsPerBar_{4};
    std::atomic<uint8_t>  barCount_{SequencerLimits::MAX_SEQ_LENGTH / 4};
    std::atomic<bool>     audible_{true};
    std::atomic<bool>     running_{false};
    std::atomic<uint32_t> posSamples_{0};
    std::atomic<uint32_t> elapsed_{0};
    std::atomic<uint32_t> countInLeft_{0};    // pre-roll samples still to play
    std::atomic<uint32_t> posAt_{0};          // the render's frame the position is for
    std::atomic<uint32_t> waits_{0};          // samples until what is heard starts to move
    uint32_t              countInTotal_ = 0;
    std::atomic<uint32_t> leadAsked_{0}, lead_{0};
    std::atomic<uint32_t> version_{0}, leadPos_{0}, leadHeardAt_{0}, leadCountIn_{0};
    std::unique_ptr<Span[]> past_;            // the lead's last blocks, a ring
    uint32_t              spanAt_ = 0, spanFrom_ = 0;
    std::atomic<bool>     countInEnded_{false};
    std::mutex            cmdMutex_;
    std::atomic<uint32_t> cmdSeq_{0};
    std::atomic<uint32_t> cmdPos_{0};
    std::atomic<uint32_t> cmdCountIn_{0};
    std::atomic<uint32_t> appliedSeq_{0};
    std::atomic<TransportHook> hook_{nullptr};
    void * hookCtx_ = nullptr;
};

} // namespace crosspad

/// The platform's one metronome (CrosspadPlatform.cpp on ESP-IDF), declared at
/// global scope where it is defined.
crosspad::MetronomeNode& getMetronome();
