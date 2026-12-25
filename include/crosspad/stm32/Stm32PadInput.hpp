// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace crosspad {

struct Stm32Settings;

/**
 * @brief Tells a finger on the pads from an instrument on the STM32's MIDI IN.
 *
 * Both arrive as notes on one link. The STM32 stamps its own pads with the
 * channel of Settings (Stm32Settings::midiChannel) and, from firmware 1.11,
 * says PAD_TOUCH before each hit. A note on that channel, in the pads' range,
 * with a touch open for its pad is a finger's; every other note is played by
 * somebody outside and goes the way of any host's note, on the channel it
 * came with.
 *
 * It keeps who holds what, so a note-off ends the note it belongs to, and so
 * the pads can be let go when a part of the stream was lost (takeHeld()).
 * One thread: the one that parses the link.
 */
class Stm32PadInput {
public:
    /// What the STM32 on this board is set to, read for each message.
    struct Link {
        uint8_t channel    = 0;       ///< the pads' channel, 0-based
        int     noteOffset = 0;
        bool    touchFirst = false;   ///< it says PAD_TOUCH before every hit
    };
    enum class Who : uint8_t {
        Nobody,    ///< of a finger's note that has ended already
        Finger,
        Outside,
    };
    struct Note {
        Who     who = Who::Nobody;
        uint8_t pad = 0xFF;           ///< Finger: the pad, 0..15
    };
    struct Held { uint16_t fingers, outside; };   ///< bit n: pad n

    /// Whether these settings make the STM32 open a press window, and so say
    /// PAD_TOUCH, before a hit. With no window at all it does not.
    static bool opensWindow(const Stm32Settings& stm);

    /// PAD_TOUCH from the STM32.
    void touch(uint8_t pad, bool touching);
    /// It has said PAD_TOUCH since the start, so its firmware does.
    bool touches() const { return touches_; }

    Note noteOn(uint8_t channel, uint8_t note, const Link& link);
    Note noteOff(uint8_t channel, uint8_t note, const Link& link);
    Note pressure(uint8_t channel, uint8_t note, const Link& link) const;

    /// An outside note plays @p pad, or no longer does.
    void outsideHolds(uint8_t pad, bool on);
    /// The pads held as far as this knows, and forgets them: their note-offs
    /// may be in what was lost. A finger's that comes after all is Nobody's.
    Held takeHeld();

private:
    uint16_t open_       = 0;   ///< touched, no hit yet
    uint16_t fingers_    = 0;
    uint16_t letGo_      = 0;   ///< fingers takeHeld() let go, their note-off not seen
    uint16_t outsideOwn_ = 0;   ///< outside notes on the pads' own channel and notes
    uint16_t outside_    = 0;   ///< pads outside notes play
    uint8_t  heldOn_[16] = {};  ///< the channel each finger's hit came on
    bool     touches_    = false;
};

} // namespace crosspad
