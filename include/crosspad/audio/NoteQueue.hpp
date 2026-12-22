// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file NoteQueue.hpp
 * @brief Notes on their way to an engine, each played at its own frame.
 *
 * Any thread pushes; the engine's render takes them: render() has the engine
 * mix up to a note's frame, plays the note, and goes on from there. So an
 * engine that knows nothing of time gets its notes to the sample. No lock and
 * no allocation on either side.
 */

#include "crosspad/audio/NoteTime.hpp"

#include <atomic>
#include <cstdint>

namespace crosspad {

struct NoteEvent {
    uint32_t at = 0;          ///< frame of the render (NoteTime)
    uint8_t  op = 0;          ///< the engine's own
    uint8_t  note = 0;
    uint8_t  velocity = 0;
    uint8_t  pad = 0;
    uint8_t  key = 0;
    int8_t   transpose = 0;
    float    value = 0;
};

class NoteQueue {
public:
    static constexpr uint32_t kSize  = 256;
    static constexpr uint32_t kLanes = 128;

    NoteQueue() {
        for (uint32_t i = 0; i < kSize; ++i) cells_[i].seq.store(i, std::memory_order_relaxed);
    }

    /// Notes of one @p lane (a pad, a key) stay in the order they came, and an
    /// end never gets ahead of its beginning. False when nothing takes them
    /// any more: the caller plays it itself.
    bool push(NoteEvent e, uint8_t lane) {
        auto& last = last_[lane % kLanes];
        const uint32_t before = last.load(std::memory_order_relaxed);
        const int32_t back = static_cast<int32_t>(before - e.at);
        if (back > 0 && back < kOrder) e.at = before;
        last.store(e.at, std::memory_order_relaxed);

        uint32_t at = head_.load(std::memory_order_relaxed);
        for (;;) {
            Cell& c = cells_[at % kSize];
            const int32_t ahead = static_cast<int32_t>(c.seq.load(std::memory_order_acquire) - at);
            if (ahead < 0) return false;
            if (ahead > 0) { at = head_.load(std::memory_order_relaxed); continue; }
            if (head_.compare_exchange_weak(at, at + 1, std::memory_order_relaxed)) {
                c.event = e;
                c.seq.store(at + 1, std::memory_order_release);
                return true;
            }
        }
    }

    /// Render thread: @p mix(from, frames) for the stretches between the notes
    /// of the block that begins at @p blockAt, @p play(event) for each of them.
    template <class Mix, class Play>
    void render(uint32_t blockAt, uint32_t frames, Mix mix, Play play) {
        take(blockAt);
        uint32_t done = 0, n = 0;
        for (; n < waiting_; ++n) {
            const int32_t in = static_cast<int32_t>(due_[n].at - blockAt);
            if (in >= static_cast<int32_t>(frames)) break;
            if (in < 0) late_.fetch_add(1, std::memory_order_relaxed);
            if (in > static_cast<int32_t>(done)) {
                mix(done, static_cast<uint32_t>(in) - done);
                done = static_cast<uint32_t>(in);
            }
            play(due_[n]);
        }
        for (uint32_t i = n; i < waiting_; ++i) due_[i - n] = due_[i];
        waiting_ -= n;
        if (done < frames) mix(done, frames - done);
    }

    /// Notes that came after their frame was rendered, and began with the next
    /// block: of every queue.
    static uint32_t late() { return late_.load(std::memory_order_relaxed); }

private:
    static constexpr int32_t kOrder = 1 << 17;   ///< a few seconds: further off, another life of the clock

    void take(uint32_t blockAt) {
        while (waiting_ < kSize) {
            Cell& c = cells_[tail_ % kSize];
            if (c.seq.load(std::memory_order_acquire) != tail_ + 1) return;
            const NoteEvent e = c.event;
            c.seq.store(tail_ + kSize, std::memory_order_release);
            ++tail_;
            uint32_t i = waiting_++;
            for (; i > 0 && static_cast<int32_t>(due_[i - 1].at - blockAt) > static_cast<int32_t>(e.at - blockAt); --i)
                due_[i] = due_[i - 1];
            due_[i] = e;
        }
    }

    struct Cell {
        std::atomic<uint32_t> seq{0};
        NoteEvent event;
    };
    Cell cells_[kSize];
    std::atomic<uint32_t> head_{0};
    std::atomic<uint32_t> last_[kLanes] = {};
    static inline std::atomic<uint32_t> late_{0};
    uint32_t  tail_ = 0;
    NoteEvent due_[kSize];       ///< by frame; same frame, as they came
    uint32_t  waiting_ = 0;
};

} // namespace crosspad
