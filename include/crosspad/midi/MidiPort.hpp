// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace crosspad {

/// The MIDI connections a CrossPad has.
enum class MidiPort : uint8_t { None, Stm32, Usb, Ble };

/**
 * @brief While it lives, the calling thread handles a message from @p port.
 *
 * What a message makes the CrossPad play goes out through MidiInputHandler to
 * every port but the one it came from: sent back it is an echo its sender did
 * not ask for, and two CrossPads would bounce it between them without end. A
 * platform holds one around the dispatch of each port's channel messages.
 * Other threads -- a finger on a pad meanwhile -- and SysEx are not affected.
 */
class MidiPortScope {
public:
    explicit MidiPortScope(MidiPort port);
    ~MidiPortScope();
    MidiPortScope(const MidiPortScope&) = delete;
    MidiPortScope& operator=(const MidiPortScope&) = delete;

    /// The port whose message the calling thread is handling.
    static MidiPort current();

private:
    MidiPort outer_;
};

} // namespace crosspad
