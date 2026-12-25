// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/live/LiveSequencer.hpp"

#include <algorithm>
#include <cmath>

namespace crosspad::live {
namespace {
/// An edit replayed here is ahead of the state that follows it: a difference
/// counts once it has lasted.
constexpr uint32_t kApartMs = 400;
constexpr uint32_t kBeatsPerBar = 4;
constexpr float kBpmStep = 0.05f;

uint8_t linesPerBeat(Quantization q)
{
    switch (q) {
        case Quantization::Quarter:          return 1;
        case Quantization::Eighth:           return 2;
        case Quantization::Sixteenth:        return 4;
        case Quantization::ThirtySecond:     return 8;
        case Quantization::EighthTriplet:    return 3;
        case Quantization::SixteenthTriplet: return 6;
        case Quantization::Off:              break;
    }
    return (uint8_t)SequencerLimits::PPQ;
}
} // namespace

int LiveSequencer::getClickPos() const
{
    if (!on()) return in_.getClickPos();
    const Transport t = b_.transport();
    return (int)(t.progress * (float)(t.sceneBars * kBeatsPerBar)) % (int)kBeatsPerBar;
}

void LiveSequencer::follow(SequencerController& shown, uint32_t nowMs)
{
    if (!on()) return;
    const Transport t = b_.transport();
    playHits(t);
    if ((uint8_t)shown.getMode() != t.seqMode || (uint8_t)shown.getState() != t.seqState) {
        shown.setMode((SequencerMode)t.seqMode);
        shown.setState((SequencerState)t.seqState);   // Idle clears the mode
    }
    const bool scene = t.scene < in_.sceneCount() && in_.activeScene() != t.scene;
    const bool bpm = t.bpm > 0.0f && std::fabs(in_.getClickBpm() - t.bpm) > kBpmStep;
    const bool click = shown.getClickActive() != t.click;
    if (!scene && !bpm && !click) { apart_ = false; return; }
    if (!apart_) { apart_ = true; apartSince_ = nowMs; }
    if (nowMs - apartSince_ < kApartMs) return;
    apart_ = false;
    if (scene) in_.select(t.scene);
    if (bpm) shown.setBpm(t.bpm);
    if (click) shown.setClickActive(t.click);
}

void LiveSequencer::release(uint32_t ticks, bool all)
{
    for (uint8_t p = 0; p < 16; ++p) {
        if (!(held_ & (1u << p))) continue;
        if (!all && left_[p] > ticks) { left_[p] -= ticks; continue; }
        held_ &= (uint16_t)~(1u << p);
        sink_(p, 0, false);
    }
}

void LiveSequencer::playHits(const Transport& t)
{
    if (!sink_) return;
    const bool plays = (SequencerState)t.seqState == SequencerState::Running && t.sceneBars;
    if (!plays) { release(0, true); hitScene_ = -1; return; }
    const uint32_t loop = t.sceneBars * kBeatsPerBar * SequencerLimits::PPQ;
    const uint32_t now = std::min(loop - 1, (uint32_t)(t.progress * (float)loop));
    /* A step back is the loop's end, or a correction of a few ticks: then
     * nothing is played twice. */
    const bool same = hitScene_ == t.scene;
    const uint32_t gone = same ? (now + loop - hitTick_) % loop : now + 1;
    if (same && gone > loop / 2) return;
    const uint32_t from = same ? hitTick_ + 1 : 0;
    hitScene_ = t.scene;
    hitTick_ = now;
    if (!gone) return;
    release(gone, false);
    uint32_t at, len;
    uint8_t pad, vel;
    for (uint16_t i = 0; i < in_.sceneEventCount(t.scene); ++i) {
        if (!in_.sceneNote(t.scene, i, at, len, pad, vel) || pad >= 16) continue;
        if ((at + loop - from) % loop >= gone || in_.padMuted(pad)) continue;
        if (in_.soloPad() < 16 && in_.soloPad() != pad) continue;
        if (held_ & (1u << pad)) sink_(pad, 0, false);
        held_ |= (uint16_t)(1u << pad);
        left_[pad] = std::max<uint32_t>(len, SequencerLimits::PPQ / 8);
        sink_(pad, vel, true);
    }
}

void LiveSequencer::played(uint8_t pad, uint8_t velocity)
{
    if (!on() || !velocity) return;
    const Transport t = b_.transport();
    const auto mode = (SequencerMode)t.seqMode;
    if ((SequencerState)t.seqState != SequencerState::Running ||
        (mode != SequencerMode::Record && mode != SequencerMode::Overdub) || !t.sceneBars) return;
    const uint32_t loop = t.sceneBars * kBeatsPerBar * SequencerLimits::PPQ;
    const uint32_t grid = SequencerLimits::PPQ / linesPerBeat(in_.quantization());
    const uint32_t at = ((uint32_t)std::lround(t.progress * loop / grid) * grid) % loop;
    uint32_t ticks, len;
    uint8_t p, v;
    for (uint16_t i = 0; i < in_.sceneEventCount(t.scene); ++i)
        if (in_.sceneNote(t.scene, i, ticks, len, p, v) && p == pad && ticks == at) return;
    in_.addSceneNote(t.scene, at, pad, velocity, SequencerLimits::PPQ / 4);
}

} // namespace crosspad::live
