// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file NoteTime.hpp
 * @brief Which frame of the render a note sounds at.
 *
 * A device takes its sound in bites: what is played meanwhile can at best
 * begin with the next one, and then every note of a bite would begin together.
 * RenderClock lays the time of day on the render's frames, so a note keeps its
 * distance to the one before it, for a delay that is the same for all of them
 * -- the longest a note has to wait anyway. A player that knows its notes
 * beforehand (the sequencer) names the frame itself, with NoteTime::At.
 *
 * Frames are counted in 32 bits and compared by difference.
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>

/* The board renders 64 frames at a time and its image has no room to spare:
 * there a note begins with the next block, and nothing below is compiled in. */
#ifndef CROSSPAD_NOTE_TIME
#if defined(ESP_PLATFORM)
#define CROSSPAD_NOTE_TIME 0
#else
#define CROSSPAD_NOTE_TIME 1
#endif
#endif

namespace crosspad {

inline constexpr bool kNoteTime = CROSSPAD_NOTE_TIME != 0;

class RenderClock {
public:
    /// The one of the platform's render.
    static RenderClock& main() {
        static RenderClock clock;
        return clock;
    }

    static int64_t nowNs() {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
                   std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // ── The render ────────────────────────────────────────────────────────

    /// Somebody asks for @p frames now (at the engine's rate, a fraction
    /// included when the device has another), and blocks are rendered for it.
    void passBegins(int64_t now, double frames, uint32_t rate) {
        const double line = static_cast<double>(now) - taken_ * 1e9 / rate;
        if (rate != rate_ || passes_ == 0 || std::fabs(line - origin_) > kLostNs) {
            /* The first, another device, or one that had stopped. */
            rate_   = rate;
            taken_  = static_cast<double>(rendered_);
            origin_ = static_cast<double>(now) - taken_ * 1e9 / rate;
            passes_ = 0;
            reach_ = reachWas_ = 0;
            reachPasses_ = 0;
        } else {
            /* The wakeups are late by a little, now more, now less. */
            origin_ += (line - origin_) * std::max(1.0 / (passes_ + 1), 0.002);
        }
        if (passes_ < 1000) ++passes_;
        begun_ = taken_;
        taken_ += frames;
        originPub_.store(static_cast<int64_t>(origin_), std::memory_order_relaxed);
        ratePub_.store(rate, std::memory_order_release);
    }

    void blockDone(uint32_t frames) {
        rendered_ += frames;
        blockAt_.store(static_cast<uint32_t>(rendered_), std::memory_order_release);
    }

    void passEnds() {
        /* How far the render is past what had been taken when it was asked:
         * the first frame a note played from then on can still have. */
        reach_ = std::max(reach_, static_cast<double>(rendered_) - begun_);
        reachPub_.store(static_cast<uint32_t>(std::lround(std::max(reach_, reachWas_))), std::memory_order_relaxed);
        /* The longest of the last seconds: it depends on how the blocks happen
         * to fall on the pieces asked for, and a delay is to stay the same. */
        if (++reachPasses_ >= kReachPasses) { reachWas_ = reach_; reach_ = 0; reachPasses_ = 0; }
    }

    // ── Any thread ────────────────────────────────────────────────────────

    /// Somebody renders by this clock.
    bool runs() const { return kNoteTime && ratePub_.load(std::memory_order_acquire) != 0; }

    /// First frame of the block being rendered, or of the next one.
    uint32_t blockAt() const { return blockAt_.load(std::memory_order_acquire); }

    /// Where a note made at @p now sounds.
    uint32_t liveAt(int64_t now) const {
        const uint32_t rate = ratePub_.load(std::memory_order_acquire);
        if (!rate) return blockAt();
        const double since = static_cast<double>(now - originPub_.load(std::memory_order_relaxed));
        return static_cast<uint32_t>(static_cast<int64_t>(since * rate / 1e9)
                                     + reachPub_.load(std::memory_order_relaxed) + rate / kSlackDiv);
    }

    /// How far ahead of the render a thread that wakes every few ms has to
    /// name its notes for each to be there in time.
    uint32_t leadFrames() const {
        const uint32_t rate = ratePub_.load(std::memory_order_acquire);
        return rate ? reachPub_.load(std::memory_order_relaxed) + rate * kLeadMs / 1000 : 0;
    }

private:
    static constexpr double   kLostNs   = 30e6;
    static constexpr uint32_t kSlackDiv = 2000;   ///< half a ms for a pass that comes early
    static constexpr uint32_t kLeadMs   = 6;
    static constexpr uint32_t kReachPasses = 1000;

    double   origin_ = 0;      ///< ns at which frame 0 would have been taken
    double   taken_ = 0;       ///< frames asked for so far
    double   begun_ = 0;       ///< ... before this pass
    double   reach_ = 0, reachWas_ = 0;   ///< in this stretch of passes, in the last one
    uint32_t reachPasses_ = 0;
    uint64_t rendered_ = 0;
    uint32_t rate_ = 0;
    uint32_t passes_ = 0;

    std::atomic<int64_t>  originPub_{0};
    std::atomic<uint32_t> ratePub_{0};
    std::atomic<uint32_t> reachPub_{0};
    std::atomic<uint32_t> blockAt_{0};
};

/// The frame of the note this thread is dealing with.
class NoteTime {
public:
    /// As given by who plays it, else where a note made now sounds.
    static uint32_t frame() {
        if (!kNoteTime) return 0;
        return t_given ? t_at : RenderClock::main().liveAt(RenderClock::nowNs());
    }
    /// True when the player named the frame.
    static bool given() { return t_given; }

    /// While it lives, the notes played on this thread sound at @p frame.
    class At {
    public:
        explicit At(uint32_t frame) {
            if (!kNoteTime) return;
            was_ = t_at; wasGiven_ = t_given;
            t_at = frame; t_given = true;
        }
        ~At() { if (kNoteTime) { t_at = was_; t_given = wasGiven_; } }
        At(const At&) = delete;
        At& operator=(const At&) = delete;
    private:
        uint32_t was_ = 0;
        bool     wasGiven_ = false;
    };

private:
    static inline thread_local uint32_t t_at = 0;
    static inline thread_local bool     t_given = false;
};

} // namespace crosspad
