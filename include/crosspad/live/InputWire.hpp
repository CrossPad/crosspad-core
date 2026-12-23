// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file InputWire.hpp
 * @brief A CrossPad played and operated from the computer that shows it: the
 *        frame.
 *
 *   F0 7D 1F 0D <kind> <a> <b: 2 x 7 bit> <c: 2 x 7 bit> F7
 *
 * One input a frame, in the order they were made. While something is held the
 * computer sends a frame at least every kInputAliveMs; the CrossPad lets go of
 * everything once none has come for kInputLapseMs, so that a pulled cable
 * leaves no note hanging. An input it does not take is answered with Refused.
 */

#include <cstddef>
#include <cstdint>

namespace crosspad::live {

constexpr uint8_t  kInputSub = 0x0D;
constexpr size_t   kInputFrame = 11;
constexpr uint32_t kInputAliveMs = 150, kInputLapseMs = 500;

enum class InputKind : uint8_t {
    /* the computer */
    Alive = 0,         ///< nothing new, what is held is still held
    Pointer,           ///< a: PointerPhase, b and c: x and y on the panel
    Turn,              ///< the encoder; a: 64 + detents
    Push,              ///< the encoder's button; a: down
    Power,             ///< a: 0 a click, 1 a hold
    Pad,               ///< a: the pad, b: velocity, 0 lets go
    Pressure,          ///< a: the pad, b: 0..255
    /* the CrossPad */
    Refused = 0x11,    ///< a: InputRefusal
};
enum class PointerPhase : uint8_t { Up = 0, Down, Move };
enum class InputRefusal : uint8_t {
    None = 0,
    OnDevice,          ///< a question or a text that only a hand on the CrossPad may answer
    SwitchedOff,       ///< its Settings do not allow it
};

struct Input {
    InputKind kind = InputKind::Alive;
    uint8_t   a = 0;
    uint16_t  b = 0, c = 0;
};

/// Writes kInputFrame bytes.
size_t inputFrame(uint8_t* out, const Input& in);
/// False for anything that is not one, a value out of its range included.
bool parseInput(const uint8_t* d, size_t n, Input& out);

} // namespace crosspad::live
