// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/live/LiveSockets.hpp"

#include <algorithm>
#include <cmath>

#include "crosspad/platform/PlatformServices.hpp"

namespace crosspad::live {
namespace {
/// As long as something is being set here the CrossPad's state is a little behind.
constexpr uint32_t kHoldMs = 400;

bool same(const Sockets& a, const Sockets& b)
{
    if (a.outputs != b.outputs || a.inputs != b.inputs || a.pairs != b.pairs) return false;
    for (int i = 0; i < a.outputs; ++i) if (a.out[i].name != b.out[i].name || a.out[i].bus != b.out[i].bus) return false;
    for (int i = 0; i < a.inputs; ++i) if (a.in[i].channel != b.in[i].channel || a.in[i].sources != b.in[i].sources) return false;
    return true;
}
} // namespace

bool LiveSockets::follow(uint32_t nowMs)
{
    if (touched_) { touched_ = false; setAt_ = nowMs; }
    const uint32_t rev = b_.revision(Section::Sockets);
    if (rev == seen_ || (setAt_ && nowMs - setAt_ < kHoldMs)) return false;
    seen_ = rev;
    setAt_ = 0;
    if (!rev) return false;                        // gone: the last state stays
    const Sockets now = b_.sockets();
    const bool other = !same(s_, now);
    s_ = now;
    auto& ps = getPlatformServices();
    ps.outputLevels = s_.outputs ? &levels_ : nullptr;
    ps.inputGain = s_.inputs ? &gain_ : nullptr;
    ps.inputPairs = s_.pairs ? &pairs_ : nullptr;
    return other;
}

bool LiveSockets::Levels::setLevel(int i, int level)
{
    if (!valid(i)) return false;
    o.s_.out[i].level = (uint8_t)std::clamp(level, 0, 100);
    return o.touched();
}
bool LiveSockets::Levels::setMuted(int i, bool muted)
{
    if (!valid(i)) return false;
    o.s_.out[i].muted = muted;
    return o.touched();
}
bool LiveSockets::Gain::setGainDb(int i, float db)
{
    if (!valid(i)) return false;
    auto& in = o.s_.in[i];
    in.gain = (int8_t)std::clamp((int)std::lround(db / stepDb()), std::min<int>(in.min, in.max), std::max<int>(in.min, in.max));
    return o.touched();
}
bool LiveSockets::Gain::setSource(int i, int k)
{
    if (k < 0 || k >= sources(i)) return false;
    o.s_.in[i].source = (uint8_t)k;
    return o.touched();
}
bool LiveSockets::Pairs::setPair(int i)
{
    if (i < 0 || i >= pairs()) return false;
    o.s_.pair = (uint8_t)i;
    return true;
}
bool LiveSockets::Pairs::isConnected(const char* channelName) const
{
    for (int i = 0; i < o.s_.inputs; ++i) if (o.s_.in[i].channel == channelName) return o.s_.in[i].connected;
    return true;                                   // not an input: always there
}
const char* LiveSockets::Pairs::inputOn(int codec) const
{
    if (codec < 0 || codec >= (int)Sockets::kCodecs || o.s_.onCodec[codec].empty()) return nullptr;
    return o.s_.onCodec[codec].c_str();
}

} // namespace crosspad::live
