// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/stm32/Stm32PadInput.hpp"

#include "crosspad/settings/Stm32Settings.hpp"
#include "crosspad/stm32/Stm32NoteMap.hpp"

namespace crosspad {

namespace {
uint16_t bitOf(uint8_t pad) { return static_cast<uint16_t>(1u << pad); }
} // namespace

bool Stm32PadInput::opensWindow(const Stm32Settings& stm) {
    if (stm.pressDebounceMs == 0) return false;
    return !(stm.hitMode == 1 && stm.hitMinMs == 0 && stm.hitPeakDrop == 0 && stm.hitPeakSamples <= 1);
}

void Stm32PadInput::touch(uint8_t pad, bool touching) {
    if (pad >= 16) return;
    touches_ = true;
    if (touching) open_ |= bitOf(pad);
    else          open_ &= static_cast<uint16_t>(~bitOf(pad));
}

Stm32PadInput::Note Stm32PadInput::noteOn(uint8_t channel, uint8_t note, const Link& link) {
    const uint8_t pad = channel == link.channel ? stm32NoteToPad(note, link.noteOffset) : 0xFF;
    if (pad == 0xFF) return {Who::Outside, 0xFF};
    const uint16_t bit = bitOf(pad);
    const bool touched = open_ & bit;
    letGo_ &= static_cast<uint16_t>(~bit);
    open_ &= static_cast<uint16_t>(~bit);   // the hit ends the touch
    if (link.touchFirst && !touched) {
        outsideOwn_ |= bit;
        return {Who::Outside, 0xFF};
    }
    fingers_ |= bit;
    heldOn_[pad] = channel;
    return {Who::Finger, pad};
}

Stm32PadInput::Note Stm32PadInput::noteOff(uint8_t channel, uint8_t note, const Link& link) {
    const uint8_t pad = stm32NoteToPad(note, link.noteOffset);
    if (pad == 0xFF) return {Who::Outside, 0xFF};
    const uint16_t bit = bitOf(pad);
    // The channel the hit came on too: Settings may have changed it since.
    if ((fingers_ & bit) && (channel == link.channel || channel == heldOn_[pad])) {
        fingers_ &= static_cast<uint16_t>(~bit);
        return {Who::Finger, pad};
    }
    if (channel != link.channel) return {Who::Outside, 0xFF};
    if (letGo_ & bit) {
        letGo_ &= static_cast<uint16_t>(~bit);
        return {};
    }
    outsideOwn_ &= static_cast<uint16_t>(~bit);
    return {Who::Outside, 0xFF};
}

Stm32PadInput::Note Stm32PadInput::pressure(uint8_t channel, uint8_t note, const Link& link) const {
    const uint8_t pad = channel == link.channel ? stm32NoteToPad(note, link.noteOffset) : 0xFF;
    if (pad == 0xFF) return {Who::Outside, 0xFF};
    if (fingers_ & bitOf(pad)) return {Who::Finger, pad};
    return {(outsideOwn_ & bitOf(pad)) ? Who::Outside : Who::Nobody, 0xFF};
}

void Stm32PadInput::outsideHolds(uint8_t pad, bool on) {
    if (pad >= 16) return;
    if (on) outside_ |= bitOf(pad);
    else    outside_ &= static_cast<uint16_t>(~bitOf(pad));
}

Stm32PadInput::Held Stm32PadInput::takeHeld() {
    const Held held{fingers_, outside_};
    letGo_ |= fingers_;
    fingers_ = outsideOwn_ = outside_ = 0;   // an open touch stays: its hit may still come
    return held;
}

} // namespace crosspad
