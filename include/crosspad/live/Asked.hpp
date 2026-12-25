// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "crosspad/live/BoardModel.hpp"

#include <atomic>
#include <chrono>

namespace crosspad::live {

/**
 * Work a screen asked for that the CrossPad does. Until its report moves the
 * state from before must not be taken for the answer, so it counts as busy --
 * for a while: work refused there, or over at once, moves nothing.
 */
class Asked {
public:
    static constexpr int64_t kPatienceMs = 700;

    explicit Asked(const BoardModel& b) : b_(b) {}
    void now() { revision_.store(b_.revision(Section::Work)); at_.store(ms()); }
    bool pending() const
    {
        const int64_t at = at_.load();
        return at >= 0 && b_.revision(Section::Work) == revision_.load() && ms() - at < kPatienceMs;
    }

private:
    static int64_t ms()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    const BoardModel& b_;
    std::atomic<uint32_t> revision_{0};
    std::atomic<int64_t> at_{-1};
};

} // namespace crosspad::live
