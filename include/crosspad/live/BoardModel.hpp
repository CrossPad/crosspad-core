// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file BoardModel.hpp
 * @brief The CrossPad a computer shows, as that one last said it is.
 *
 * Fed the state frames (LiveState.hpp) from whatever thread they come in on,
 * read from any. Between two transport frames the position runs on at the
 * tempo, by the board's own tick, which the platform gives (setClock()): the
 * same tick the screen is drawn at. Nothing here guesses: a section that never
 * came is not there (has()).
 */

#include "crosspad/live/LiveState.hpp"

#include <mutex>

namespace crosspad::live {

class BoardModel {
public:
    /// The board's tick now, 0 while no CrossPad is followed: time stands still then.
    using Clock = uint32_t (*)();
    void setClock(Clock c) { clock_ = c; }

    /// A message as it arrived. False: not a state frame, or one that is wrong. A section of a newer
    /// firmware's is passed over.
    bool apply(const uint8_t* d, size_t n);

    /// Frames were missed since the last call: ask for everything again.
    bool takeGap();
    /// Another CrossPad, or this one started again: nothing is known.
    void reset();

    /// The state channel is there and every section but the meters has come. Stays true
    /// when the CrossPad goes: the last state is what is shown.
    bool live() const;
    bool has(Section s) const;
    /// Moves with every frame taken of that section.
    uint32_t revision(Section s) const;

    /// Moved on to now.
    Transport transport() const;
    Song   song() const   { return read(song_); }
    Kit    kit() const    { return read(kit_); }
    Work   work() const   { return read(work_); }
    Leds   leds() const   { return read(leds_); }
    Meters meters() const { return read(meters_); }
    Device device() const { return read(device_); }
    /// @p tick: when the CrossPad was there, by its own clock (28 bits).
    Place  place(uint32_t& tick) const;

    Sockets sockets() const { return read(sockets_); }
    Apps apps() const { return read(apps_); }

    struct Stats { uint32_t frames = 0, bad = 0, gaps = 0; };
    Stats stats() const { return read(stats_); }

private:
    template <class T> T read(const T& v) const { std::lock_guard<std::mutex> l(mutex_); return v; }

    mutable std::mutex mutex_;
    Clock clock_ = nullptr;
    Transport transport_; Song song_; Kit kit_; Work work_; Leds leds_; Meters meters_; Device device_; Place place_; Sockets sockets_; Apps apps_;
    uint32_t transportTick_ = 0, placeTick_ = 0;
    uint32_t revision_[kSections] = {};
    int      seq_ = -1;            ///< of the last frame; -1 before one
    bool     gap_ = false;
    Stats    stats_;
};

/// The one this process shows.
BoardModel& boardModel();

} // namespace crosspad::live
