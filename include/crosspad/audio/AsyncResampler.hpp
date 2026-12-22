// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file AsyncResampler.hpp
 * @brief Stereo ring between two clocks: asynchronous sample-rate conversion.
 *
 * One thread writes at its clock and rate (the engine, a capture device), one
 * reads at its own (a playback device, the engine). The reader converts with a
 * polyphase windowed-sinc filter whose ratio is inRate/outRate times a small
 * correction that steers the ring's fill level to a target, so two crystals
 * that disagree by some ppm never run the ring dry or over.
 *
 * write() and read() are lock-free and allocate nothing; configure() and
 * reset() may only run while neither is running. Time is the caller's, in
 * nanoseconds of one monotonic clock shared by both sides: the fill level is
 * judged as if the writer produced continuously, not a block at a time, which
 * would otherwise show as a slow sawtooth when the two block periods are close.
 *
 * Where the reader can have the writer write (a device that asks for its
 * sound, an engine that renders on that thread) there is one clock and nothing
 * to steer: lacking() says how much a read still needs, readPulled() takes it,
 * and the delay is the filter's alone, or none at equal rates. A reader may
 * change between the two ways from one read to the next.
 */

#include "crosspad/audio/AudioRingBuffer.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(__GNUC__) && !defined(__clang__)
#define CP_RESAMPLER_HOT __attribute__((optimize("O3")))
#else
#define CP_RESAMPLER_HOT
#endif

namespace crosspad {

class AsyncResampler {
    // Ahead of who uses them: their type is deduced.
    static auto into(float* stereo) {
        return [stereo](uint32_t at, const float* src, uint32_t n) {
            std::memcpy(stereo + at * 2, src, n * 2 * sizeof(float));
        };
    }
    static auto into(int16_t* stereo) {
        return [stereo](uint32_t at, const float* src, uint32_t n) {
            for (uint32_t i = 0; i < n * 2; ++i) {
                const float v = std::min(32767.0f, std::max(-32768.0f, src[i] * 32768.0f));
                stereo[at * 2 + i] = static_cast<int16_t>(std::lrintf(v));
            }
        };
    }

public:
    struct Config {
        uint32_t inRate  = 48000;
        uint32_t outRate = 48000;
        /// Block sizes expected of each side; the real ones are followed.
        uint32_t inBlock  = 256;
        uint32_t outBlock = 256;
        /// Both sides run off one clock: with equal rates the samples pass
        /// through untouched and nothing is primed or steered.
        bool locked = false;
        /// The writer stops now and then on purpose (a player behind a sink):
        /// running out because it did is no underrun and costs no latency.
        bool pausable = false;
    };

    struct Stats {
        uint32_t underruns     = 0;  ///< times the reader ran out
        uint64_t shortFrames   = 0;  ///< output frames of silence because of it
        uint64_t droppedFrames = 0;  ///< input frames the full ring refused
        uint32_t resyncs       = 0;  ///< times a backlog was thrown away
        float    correctionPpm = 0;
        float    fillFrames    = 0;  ///< input frames waiting, smoothed
        float    targetFrames  = 0;
    };

    static constexpr uint32_t kHalfTaps   = 40;    ///< per side, at ratio <= 1
    static constexpr uint32_t kPhases     = 512;
    static constexpr uint32_t kChunk      = 1024;  ///< output frames per DSP pass
    static constexpr double   kMaxCorrection = 0.005;

    void configure(const Config& cfg) {
        cfg_ = cfg;
        if (cfg_.inRate == 0) cfg_.inRate = 48000;
        if (cfg_.outRate == 0) cfg_.outRate = 48000;
        ratio_ = static_cast<double>(cfg_.inRate) / cfg_.outRate;
        passthrough_ = cfg_.locked && cfg_.inRate == cfg_.outRate;

        const double down = std::max(1.0, ratio_);
        half_ = static_cast<uint32_t>(std::ceil(kHalfTaps * down));
        taps_ = half_ * 2;
        if (!passthrough_) buildTable(0.5 / down - 0.5 * transition() / down);

        // A second of input: a reader that stalls loses the newest, then
        // catches up by dropping back to the target.
        ring_.resize((static_cast<size_t>(cfg_.inRate) + 1) * 2);
        work_.assign((static_cast<size_t>(kChunk * (ratio_ * 1.01)) + taps_ + 8) * 2, 0.0f);
        reset();
    }

    void reset() {
        ring_.reset();
        written_.store(0);
        lastWriteNs_.store(0);
        writeBlock_.store(cfg_.inBlock);
        pauses_.store(0);
        recovering_ = false;
        droppedFrames_.store(0);
        underruns_.store(0);
        resyncs_.store(0);
        shortFrames_.store(0);
        correctionPpm_.store(0);
        fillStat_.store(0);
        targetStat_.store(0);
        pulled_ = false;
        pulledStat_.store(false);
        prodBlock_ = cfg_.inBlock;
        lastReadNs_ = 0;
        burst_ = lastBurst_ = sinceSteer_ = 0;
        readBlock_ = cfg_.outBlock;
        margin_ = baseMargin();
        integral_ = filtered_ = corr_ = 0;
        starve();
    }

    // ── Writer ────────────────────────────────────────────────────────────

    uint32_t write(const float* stereo, uint32_t frames, int64_t nowNs) {
        return push(frames, nowNs, [stereo](float* dst, size_t at, size_t n) {
            std::memcpy(dst, stereo + at, n * sizeof(float));
        });
    }

    uint32_t write(const int16_t* stereo, uint32_t frames, int64_t nowNs) {
        return push(frames, nowNs, [stereo](float* dst, size_t at, size_t n) {
            for (size_t i = 0; i < n; ++i) dst[i] = stereo[at + i] * (1.0f / 32768.0f);
        });
    }

    // ── Reader ────────────────────────────────────────────────────────────

    /// Fills all @p frames; returns how many carry signal (the rest, silence).
    uint32_t read(float* stereo, uint32_t frames, int64_t nowNs) { return pull(frames, nowNs, into(stereo)); }
    uint32_t read(int16_t* stereo, uint32_t frames, int64_t nowNs) { return pull(frames, nowNs, into(stereo)); }

    /// Input frames to write before readPulled(@p frames) has all it needs.
    /// The first call after read() drops what that kept waiting.
    uint32_t lacking(uint32_t frames) {
        if (!pulled_) {
            pulled_ = true;
            pulledStat_.store(true, std::memory_order_relaxed);
            discard(ring_.available() / 2);
            silentPast();
            recovering_ = false;
            correctionPpm_.store(0, std::memory_order_relaxed);
        }
        if (frames == 0) return 0;
        const size_t there = ring_.available() / 2 + (straight() ? 0 : have_);
        // Rounding may put the last one on either side of a frame: one to spare.
        const size_t need = straight() ? frames
            : static_cast<size_t>(pos_ + (frames - 1) * ratio_) + half_ + 2;
        return static_cast<uint32_t>(need > there ? need - there : 0);
    }

    /// read() of a reader that saw to lacking() first.
    uint32_t readPulled(float* stereo, uint32_t frames)   { return drain(frames, into(stereo)); }
    uint32_t readPulled(int16_t* stereo, uint32_t frames) { return drain(frames, into(stereo)); }

    // ── Any thread ────────────────────────────────────────────────────────

    Stats stats() const {
        Stats s;
        s.underruns     = underruns_.load(std::memory_order_relaxed);
        s.shortFrames   = shortFrames_.load(std::memory_order_relaxed);
        s.droppedFrames = droppedFrames_.load(std::memory_order_relaxed);
        s.resyncs       = resyncs_.load(std::memory_order_relaxed);
        s.correctionPpm = correctionPpm_.load(std::memory_order_relaxed);
        s.fillFrames    = fillStat_.load(std::memory_order_relaxed);
        s.targetFrames  = targetStat_.load(std::memory_order_relaxed);
        return s;
    }

    /// Delay the conversion adds, ms: the ring at its target and the filter.
    float latencyMs() const {
        if (passthrough_) return 0;
        if (pulledStat_.load(std::memory_order_relaxed)) return straight() ? 0 : half_ * 1000.0f / cfg_.inRate;
        const float target = targetStat_.load(std::memory_order_relaxed);
        return (target + half_) * 1000.0f / cfg_.inRate;
    }

    const Config& config() const { return cfg_; }
    bool passthrough() const { return passthrough_; }

private:
    /// Width of the filter's transition band, cycles per sample at kHalfTaps.
    static double transition() { return 5.7 / (2 * kHalfTaps); }

    static double besselI0(double x) {
        double sum = 1, term = 1;
        for (int k = 1; k < 40; ++k) {
            term *= (x / (2 * k)) * (x / (2 * k));
            sum += term;
        }
        return sum;
    }

    /// kPhases + 1 rows of taps_: row p weights the input frames
    /// floor(t) - half_ + 1 .. floor(t) + half_ for t's fraction p / kPhases.
    void buildTable(double cutoff) {
        const double beta = 9.0, pi = 3.14159265358979323846;
        const double norm = besselI0(beta);
        table_.assign(static_cast<size_t>(kPhases + 1) * taps_, 0.0f);
        for (uint32_t p = 0; p <= kPhases; ++p) {
            const double frac = static_cast<double>(p) / kPhases;
            float* row = &table_[static_cast<size_t>(p) * taps_];
            double sum = 0;
            for (uint32_t k = 0; k < taps_; ++k) {
                const double t = static_cast<double>(k) - (half_ - 1) - frac;
                const double x = t / half_;
                const double w = std::fabs(x) < 1 ? besselI0(beta * std::sqrt(1 - x * x)) / norm : 0;
                const double a = 2 * cutoff * pi * t;
                const double v = 2 * cutoff * (std::fabs(a) < 1e-9 ? 1 : std::sin(a) / a) * w;
                row[k] = static_cast<float>(v);
                sum += v;
            }
            for (uint32_t k = 0; k < taps_; ++k) row[k] = static_cast<float>(row[k] / sum);
        }
    }

    /// One rate: a pulled read needs no filter.
    bool straight() const { return cfg_.inRate == cfg_.outRate; }

    template <class Fill>
    uint32_t push(uint32_t frames, int64_t nowNs, Fill fill) {
        float tmp[512];
        const uint32_t take = static_cast<uint32_t>(
            std::min<size_t>(frames, ring_.space() / 2));
        for (uint32_t done = 0; done < take;) {
            const uint32_t n = std::min<uint32_t>(take - done, 256);
            fill(tmp, static_cast<size_t>(done) * 2, static_cast<size_t>(n) * 2);
            ring_.write(tmp, static_cast<size_t>(n) * 2);
            done += n;
        }
        if (take < frames) droppedFrames_.fetch_add(frames - take, std::memory_order_relaxed);
        writeBlock_.store(frames, std::memory_order_relaxed);
        const int64_t last = lastWriteNs_.load(std::memory_order_relaxed);
        if (last && nowNs - last > kPauseNs) pauses_.fetch_add(1, std::memory_order_relaxed);
        lastWriteNs_.store(nowNs, std::memory_order_relaxed);
        written_.fetch_add(take, std::memory_order_release);
        return take;
    }

    static constexpr int64_t kPauseNs = 100000000;

    /// A read that ran out was the writer being late, not stopping.
    void countUnderrun(uint64_t frames) {
        underruns_.fetch_add(1, std::memory_order_relaxed);
        shortFrames_.fetch_add(frames, std::memory_order_relaxed);
        margin_ = std::min(margin_ * 1.5 + cfg_.inRate * 0.002, cfg_.inRate * 0.1);
    }

    /// Room for late wakeups of threads that are not real-time. A player
    /// behind a sink is the less regular writer: its first blocks after it
    /// starts come with gaps.
    double baseMargin() const { return cfg_.inRate * (cfg_.pausable ? 0.008 : 0.006); }

    /// Back to priming: nothing to convert until the ring is at its target.
    void starve() {
        primed_ = false;
        have_ = 0;
        loud_ = 0;
        pos_ = 0;
    }

    /// The filter's past, before the first sample, is silence.
    void silentPast() {
        have_ = half_ - 1;
        loud_ = 0;
        std::fill(work_.begin(), work_.begin() + have_ * 2, 0.0f);
        pos_ = half_ - 1;
    }

    void discard(size_t frames) {
        float tmp[512];
        while (frames > 0) {
            const size_t n = std::min<size_t>(frames, 256);
            if (ring_.read(tmp, n * 2) == 0) return;
            frames -= n;
        }
    }

    template <class Emit>
    uint32_t pull(uint32_t frames, int64_t nowNs, Emit emit) {
        if (frames == 0) return 0;
        if (passthrough_) return pullThrough(frames, emit);
        if (pulled_) {   // the writer is on its own again
            pulled_ = false;
            pulledStat_.store(false, std::memory_order_relaxed);
            starve();
        }

        written_.load(std::memory_order_acquire);
        const double writeBlock = writeBlock_.load(std::memory_order_relaxed);
        const int64_t last = lastWriteNs_.load(std::memory_order_relaxed);
        const double age = last ? std::max<int64_t>(0, nowNs - last) * 1e-9 : 1e9;

        // A sound server pulls several blocks back to back and then waits:
        // those reads are one, and the loop looks at the ring before it.
        const bool follows = lastReadNs_ != 0
            && nowNs - lastReadNs_ < static_cast<int64_t>(frames) * 250000000LL / cfg_.outRate;
        lastReadNs_ = nowNs;
        if (follows) {
            burst_ += frames;
        } else {
            lastBurst_ = burst_;
            burst_ = frames;
        }
        // The block sizes, held at their recent largest.
        prodBlock_ = std::max(writeBlock, prodBlock_ * 0.999);
        readBlock_ = std::max({static_cast<double>(burst_), static_cast<double>(lastBurst_),
                               follows ? readBlock_ : readBlock_ * 0.99});
        // What one read takes, what one write brings, the filter, and room
        // for the wakeups to be late.
        const double target = readBlock_ * ratio_ + prodBlock_ + half_ + margin_;

        const double fill = ring_.available() / 2 + (static_cast<double>(have_) - pos_);
        // The writer's position between its blocks.
        const double between = std::min(age * cfg_.inRate, prodBlock_);
        double level = fill + between;

        if (!primed_) {
            if (follows || level < target || age > 1.0) {
                if (recovering_) missed_ += frames;
                silence(emit, 0, frames);
                return 0;
            }
            if (recovering_) {
                recovering_ = false;
                const uint32_t pauses = pauses_.load(std::memory_order_relaxed);
                if (!cfg_.pausable) shortFrames_.fetch_add(missed_, std::memory_order_relaxed);
                else if (pauses == pausesSeen_) countUnderrun(missed_);
            }
            discard(static_cast<size_t>(level - target));
            level = target;
            primed_ = true;
            filtered_ = 0;
            sinceSteer_ = 0;
            silentPast();
        } else if (!follows && level > 2 * target + cfg_.inRate * 0.05) {
            discard(static_cast<size_t>(level - target));
            level = target;
            filtered_ = 0;
            resyncs_.fetch_add(1, std::memory_order_relaxed);
        }

        // Steer: a slow PI loop on the smoothed fill error, in seconds.
        if (!follows) {
            const double dt = static_cast<double>(sinceSteer_) / cfg_.outRate;
            sinceSteer_ = 0;
            const double error = (level - target) / cfg_.inRate;
            filtered_ += (error - filtered_) * std::min(1.0, dt / 1.0);
            integral_ += 0.01 * filtered_ * dt;
            integral_ = std::min(kMaxCorrection, std::max(-kMaxCorrection, integral_));
            corr_ = std::min(kMaxCorrection,
                             std::max(-kMaxCorrection, 0.2 * filtered_ + integral_));
            correctionPpm_.store(static_cast<float>(corr_ * 1e6), std::memory_order_relaxed);
            fillStat_.store(static_cast<float>(target + filtered_ * cfg_.inRate), std::memory_order_relaxed);
            targetStat_.store(static_cast<float>(target), std::memory_order_relaxed);
            // A margin raised by a late writer comes back down, over minutes.
            margin_ = std::max(baseMargin(), margin_ - dt * cfg_.inRate * 0.00002);
        }
        sinceSteer_ += frames;
        const uint32_t done = convertAll(frames, ratio_ * (1.0 + corr_), emit);
        if (done < frames) {
            silence(emit, done, frames - done);
            // Whether a pausable writer stopped shows only once it is back.
            if (!cfg_.pausable) countUnderrun(frames - done);
            recovering_ = true;
            missed_ = cfg_.pausable ? frames - done : 0;
            pausesSeen_ = pauses_.load(std::memory_order_relaxed);
            starve();
        }
        return done;
    }

    template <class Emit>
    uint32_t convertAll(uint32_t frames, double step, Emit emit) {
        uint32_t done = 0;
        float out[kChunk * 2];
        while (done < frames) {
            const uint32_t want = std::min(frames - done, kChunk);
            const uint32_t got = convert(out, want, step);
            if (got > 0) emit(done, out, got);
            done += got;
            if (got < want) break;
        }
        return done;
    }

    template <class Emit>
    uint32_t drain(uint32_t frames, Emit emit) {
        if (straight()) return pullThrough(frames, emit);
        const uint32_t done = convertAll(frames, ratio_, emit);
        if (done < frames) {
            silence(emit, done, frames - done);
            underruns_.fetch_add(1, std::memory_order_relaxed);
            shortFrames_.fetch_add(frames - done, std::memory_order_relaxed);
        }
        return done;
    }

    template <class Emit>
    uint32_t pullThrough(uint32_t frames, Emit emit) {
        float tmp[512];
        uint32_t done = 0;
        while (done < frames) {
            const uint32_t n = std::min<uint32_t>(frames - done, 256);
            const uint32_t got = static_cast<uint32_t>(ring_.read(tmp, static_cast<size_t>(n) * 2) / 2);
            if (got == 0) break;
            emit(done, tmp, got);
            done += got;
        }
        if (done < frames) {
            silence(emit, done, frames - done);
            if (written_.load(std::memory_order_relaxed) > 0) {
                underruns_.fetch_add(1, std::memory_order_relaxed);
                shortFrames_.fetch_add(frames - done, std::memory_order_relaxed);
            }
        }
        return done;
    }

    template <class Emit>
    void silence(Emit emit, uint32_t at, uint32_t frames) {
        static const float kZeros[512] = {};
        while (frames > 0) {
            const uint32_t n = std::min<uint32_t>(frames, 256);
            emit(at, kZeros, n);
            at += n;
            frames -= n;
        }
    }

    /// Up to @p want (<= kChunk) output frames, @p step input frames apart.
    CP_RESAMPLER_HOT uint32_t convert(float* out, uint32_t want, double step) {
        // Keep only what the next output still reaches back to.
        const size_t first = static_cast<size_t>(pos_) - (half_ - 1);
        if (first > 0) {
            std::memmove(work_.data(), work_.data() + first * 2,
                         (have_ - first) * 2 * sizeof(float));
            have_ -= first;
            loud_ -= std::min(loud_, first);
            pos_ -= static_cast<double>(first);
        }
        const size_t need = static_cast<size_t>(pos_ + (want - 1) * step) + half_ + 1;
        if (need > have_) {
            const size_t room = std::min(need, work_.size() / 2) - have_;
            const size_t was = have_;
            have_ += ring_.read(work_.data() + have_ * 2, room * 2) / 2;
            for (size_t n = have_; n > was; --n) {
                if (work_[2 * n - 2] == 0.0f && work_[2 * n - 1] == 0.0f) continue;
                loud_ = n;
                break;
            }
        }

        const float* in = work_.data();
        const float* table = table_.data();
        const uint32_t taps = taps_;
        uint32_t i = 0;
        for (; i < want; ++i) {
            const size_t at = static_cast<size_t>(pos_);
            if (at + half_ >= have_) break;
            if (at - (half_ - 1) >= loud_) {   // nothing but zeros under the filter
                out[2 * i] = out[2 * i + 1] = 0.0f;
                pos_ += step;
                continue;
            }
            const double phase = (pos_ - at) * kPhases;
            const uint32_t p = static_cast<uint32_t>(phase);
            const float a = static_cast<float>(phase - p);
            const float* c0 = table + static_cast<size_t>(p) * taps;
            const float* c1 = c0 + taps;
            const float* x = in + (at - (half_ - 1)) * 2;
            float l = 0, r = 0;
            for (uint32_t k = 0; k < taps; ++k) {
                const float c = c0[k] + a * (c1[k] - c0[k]);
                l += c * x[2 * k];
                r += c * x[2 * k + 1];
            }
            out[2 * i] = l;
            out[2 * i + 1] = r;
            pos_ += step;
        }
        return i;
    }

    Config cfg_;
    double ratio_ = 1.0;
    bool passthrough_ = false;
    uint32_t half_ = kHalfTaps;
    uint32_t taps_ = kHalfTaps * 2;
    std::vector<float> table_;

    AudioRingBuffer<float> ring_;  ///< interleaved stereo

    // Writer -> reader.
    std::atomic<uint64_t> written_{0};
    std::atomic<int64_t>  lastWriteNs_{0};
    std::atomic<uint32_t> writeBlock_{256};
    std::atomic<uint32_t> pauses_{0};

    // Reader only.
    std::vector<float> work_;  ///< the filter's input window, stereo
    size_t have_ = 0;          ///< frames in work_
    size_t loud_ = 0;          ///< frames of work_ up to the last that is not silent
    double pos_ = 0;           ///< next output, in frames of work_
    bool   pulled_ = false;    ///< the last read was readPulled()'s
    bool   primed_ = false;
    bool   recovering_ = false;  ///< ran out, not primed again yet
    uint64_t missed_ = 0;
    uint32_t pausesSeen_ = 0;
    double prodBlock_ = 0;
    double readBlock_ = 256;
    double margin_ = 0;
    double integral_ = 0;
    double corr_ = 0;
    int64_t lastReadNs_ = 0;
    uint32_t burst_ = 0, lastBurst_ = 0;  ///< frames of this pull and the one before
    uint32_t sinceSteer_ = 0;             ///< output frames since the loop ran
    double filtered_ = 0;

    std::atomic<bool>     pulledStat_{false};
    std::atomic<uint32_t> underruns_{0};
    std::atomic<uint32_t> resyncs_{0};
    std::atomic<uint64_t> shortFrames_{0};
    std::atomic<uint64_t> droppedFrames_{0};
    std::atomic<float>    correctionPpm_{0};
    std::atomic<float>    fillStat_{0};
    std::atomic<float>    targetStat_{0};
};

} // namespace crosspad
