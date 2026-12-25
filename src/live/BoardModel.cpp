// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/live/BoardModel.hpp"

#include <algorithm>
#include <cmath>

namespace crosspad::live {
namespace {
/// Longer than this without news, a running transport is not run on.
constexpr uint32_t kRunOnMs = 1000;
constexpr double kBeatsPerBar = 4.0;
constexpr uint32_t kTickMask = 0x0FFFFFFF;

double barsIn(uint32_t ms, float bpm) { return (double)ms * bpm / 60000.0 / kBeatsPerBar; }
} // namespace

BoardModel& boardModel()
{
    static BoardModel m;
    return m;
}

bool BoardModel::apply(const uint8_t* d, size_t n)
{
    if (n < 4 || d[3] != kStateSub) return false;
    Parsed p;
    const bool whole = parse(d, n, p);
    std::lock_guard<std::mutex> l(mutex_);
    if (!whole) { ++stats_.bad; gap_ = true; return false; }
    if (seq_ >= 0 && p.seq != ((unsigned)seq_ + 1) % kSeqSpan) { ++stats_.gaps; gap_ = true; }
    seq_ = (int)p.seq;
    bool ok = false;
    switch (p.section) {
        case Section::Transport:
            ok = decode(p.payload, p.size, transport_);
            if (ok) transportTick_ = p.tick;
            break;
        case Section::Song:   ok = decode(p.payload, p.size, song_); break;
        case Section::Kit:    ok = decode(p.payload, p.size, kit_); break;
        case Section::Work:   ok = decode(p.payload, p.size, work_); break;
        case Section::Leds:   ok = decode(p.payload, p.size, leds_); break;
        case Section::Meters: ok = decode(p.payload, p.size, meters_); break;
        case Section::Device: ok = decode(p.payload, p.size, device_); break;
        case Section::Place:
            ok = decode(p.payload, p.size, place_);
            if (ok) placeTick_ = p.tick;
            break;
        case Section::Sockets: ok = decode(p.payload, p.size, sockets_); break;
        case Section::Apps: ok = decode(p.payload, p.size, apps_); break;
        default: return true;
    }
    if (!ok) { ++stats_.bad; return false; }
    ++stats_.frames;
    ++revision_[(uint8_t)p.section - 1];
    return true;
}

bool BoardModel::takeGap()
{
    std::lock_guard<std::mutex> l(mutex_);
    const bool g = gap_;
    gap_ = false;
    return g;
}

void BoardModel::reset()
{
    std::lock_guard<std::mutex> l(mutex_);
    transport_ = {}; song_ = {}; kit_ = {}; work_ = {}; leds_ = {}; meters_ = {}; device_ = {}; place_ = {}; sockets_ = {};
    std::fill(std::begin(revision_), std::end(revision_), 0u);
    seq_ = -1;
    gap_ = false;
}

Place BoardModel::place(uint32_t& tick) const
{
    std::lock_guard<std::mutex> l(mutex_);
    tick = placeTick_;
    return place_;
}

bool BoardModel::has(Section s) const { return revision(s) != 0; }
uint32_t BoardModel::revision(Section s) const
{
    std::lock_guard<std::mutex> l(mutex_);
    return revision_[(uint8_t)s - 1];
}
bool BoardModel::live() const
{
    std::lock_guard<std::mutex> l(mutex_);
    for (Section s : {Section::Transport, Section::Song, Section::Kit, Section::Work, Section::Leds, Section::Device})
        if (!revision_[(uint8_t)s - 1]) return false;
    return true;
}

Transport BoardModel::transport() const
{
    const uint32_t now = clock_ ? clock_() : 0;
    std::lock_guard<std::mutex> l(mutex_);
    Transport t = transport_;
    if (!now) return t;
    /* A frame stamped a moment ahead of what is drawn is not run on. */
    const uint32_t since = (now - transportTick_) & kTickMask;
    if (since > kTickMask / 2) return t;
    const uint32_t ms = std::min(since, kRunOnMs);
    if (t.seqState == 4 && t.sceneBars) {
        const double at = t.progress + barsIn(ms, t.bpm) / t.sceneBars;
        t.progress = (float)(at - std::floor(at));
    }
    if (t.playing && !t.songCountIn) {
        const double on = barsIn(ms, t.songBpm);
        const bool inLoop = t.loopTo > t.loopFrom && t.bars < t.loopTo;
        t.bars += on;
        if (inLoop && t.bars >= t.loopTo) t.bars = t.loopFrom + std::fmod(t.bars - t.loopFrom, (double)(t.loopTo - t.loopFrom));
        if (t.seqsMode) { t.seqBars += (float)on; t.songBars += (float)on; }
    }
    return t;
}

} // namespace crosspad::live
