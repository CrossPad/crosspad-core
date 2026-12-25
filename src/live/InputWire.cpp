// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/live/InputWire.hpp"
#include "Wire.hpp"

namespace crosspad::live {
namespace {

constexpr uint16_t kMaxPoint = 1023;   // of any panel; the CrossPad knows its own

bool inRange(const Input& in)
{
    switch (in.kind) {
        case InputKind::Alive:    return true;
        case InputKind::Pointer:  return in.a <= (uint8_t)PointerPhase::Move && in.b <= kMaxPoint && in.c <= kMaxPoint;
        case InputKind::Turn:     return in.a >= 1;
        case InputKind::Push:
        case InputKind::Power:    return in.a <= 1;
        case InputKind::Pad:      return in.a < 16 && in.b <= 127;
        case InputKind::Pressure: return in.a < 16 && in.b <= 255;
        case InputKind::Refused:  return in.a <= (uint8_t)InputRefusal::SwitchedOff;
    }
    return false;
}

} // namespace

size_t inputFrame(uint8_t* out, const Input& in)
{
    out[0] = 0xF0; out[1] = 0x7D; out[2] = 0x1F; out[3] = kInputSub;
    out[4] = (uint8_t)in.kind;
    out[5] = in.a & 0x7F;
    put7(out + 6, in.b, 2);
    put7(out + 8, in.c, 2);
    out[10] = 0xF7;
    return kInputFrame;
}

bool parseInput(const uint8_t* d, size_t n, Input& out)
{
    if (n != kInputFrame || d[0] != 0xF0 || d[1] != 0x7D || d[2] != 0x1F || d[3] != kInputSub || d[10] != 0xF7) return false;
    for (size_t i = 4; i < 10; ++i) if (d[i] > 0x7F) return false;
    const Input in{(InputKind)d[4], d[5], (uint16_t)(d[6] << 7 | d[7]), (uint16_t)(d[8] << 7 | d[9])};
    if (!inRange(in)) return false;
    out = in;
    return true;
}

} // namespace crosspad::live
