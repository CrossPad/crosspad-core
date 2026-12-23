// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file StateFeed.hpp
 * @brief The CrossPad's side of the state channel: what changed, in frames.
 *
 * One task puts sections in (the GUI's, where the services may be asked), one
 * takes frames out (the MIDI task). A section goes out when its value changed
 * and its shortest interval is over; a running transport also every
 * kTransportMs. Nothing is allocated here: the platform puts the object where
 * it has room, and drops it once no computer follows.
 */

#include "crosspad/live/LiveState.hpp"

#include <mutex>

namespace crosspad { struct KitInfo; }

namespace crosspad::live {

class StateFeed {
public:
    static constexpr uint32_t kTransportMs = 100;

    /// @p tick: the board's lv_tick the value was read at.
    void put(const Transport& s, uint32_t tick);
    void put(const Song& s, uint32_t tick)   { store(Section::Song, s, tick); }
    void put(const Kit& s, uint32_t tick)    { store(Section::Kit, s, tick); }
    void put(const Work& s, uint32_t tick)   { store(Section::Work, s, tick); }
    void put(const Leds& s, uint32_t tick)   { store(Section::Leds, s, tick); }
    void put(const Meters& s, uint32_t tick) { store(Section::Meters, s, tick); }
    void put(const Device& s, uint32_t tick) { store(Section::Device, s, tick); }

    void put(const Place& s, uint32_t tick)  { store(Section::Place, s, tick); }
    void put(const Sockets& s, uint32_t tick) { store(Section::Sockets, s, tick); }
    void put(const Apps& s, uint32_t tick) { store(Section::Apps, s, tick); }

    /// Everything again: a computer has just come, or missed a frame.
    void again();

    /// The next frame due at @p nowMs into @p out (kMaxFrame bytes); its
    /// length, 0 when there is none.
    size_t next(uint8_t* out, uint32_t nowMs);

private:
    struct Slot {
        uint8_t  bytes[kMaxPayload];
        uint16_t size = 0;
        bool     due = false;
        bool     sent = false;     ///< sentAt says when
        uint32_t tick = 0, sentAt = 0;
    };
    template <class T> void store(Section id, const T& s, uint32_t tick)
    {
        uint8_t b[kMaxPayload];
        const size_t n = encode(s, b);
        store(id, b, n, tick, false);
    }
    void store(Section id, const uint8_t* b, size_t n, uint32_t tick, bool force);

    std::mutex mutex_;
    Slot slots_[kSections];
    Transport last_;               ///< the transport last queued
    uint32_t  lastTick_ = 0;
    bool      haveLast_ = false;
    unsigned  seq_ = 0;
    uint8_t   turn_ = 0;           ///< which section is asked first
};

/* The sections core can read by itself, from PlatformServices. GUI thread. */

Transport readTransport();
Song      readSong();
Sockets   readSockets();
/// The kit loader is the sampler's: its two facts come from the caller.
Kit       readKit(bool loading, int progress);
bool      kitEdited(const KitInfo& kit);

/// The current kit with its unsaved edits, on the card for a computer that did not see them made. The
/// UI's thread. False: there are none.
constexpr const char* kDraft = "/crosspad/.live/kit.json";
bool      writeDraft();
/// @p cardRoot is taken off the paths ("/sdcard").
Work      readWork(const char* cardRoot);

} // namespace crosspad::live
