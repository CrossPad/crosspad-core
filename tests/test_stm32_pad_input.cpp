// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include "crosspad/settings/Stm32Settings.hpp"
#include "crosspad/stm32/Stm32PadInput.hpp"

using namespace crosspad;
using Who = Stm32PadInput::Who;

namespace {
Stm32PadInput::Link link(uint8_t channel, bool touchFirst, int offset = 0) {
    Stm32PadInput::Link l;
    l.channel = channel;
    l.noteOffset = offset;
    l.touchFirst = touchFirst;
    return l;
}
} // namespace

TEST_CASE("stm pads: a touched note on the pads' channel is a finger, on any channel chosen", "[stm-pads]") {
    for (uint8_t ch = 0; ch < 16; ++ch) {
        Stm32PadInput in;
        const auto l = link(ch, true);
        in.touch(3, true);
        const auto on = in.noteOn(ch, 39, l);
        CHECK(on.who == Who::Finger);
        CHECK(on.pad == 3);
        CHECK(in.pressure(ch, 39, l).who == Who::Finger);
        CHECK(in.noteOff(ch, 39, l).who == Who::Finger);
        CHECK(in.pressure(ch, 39, l).who == Who::Nobody);
    }
}

TEST_CASE("stm pads: an instrument on MIDI IN is not a finger", "[stm-pads]") {
    Stm32PadInput in;
    const auto l = link(0, true);
    SECTION("on another channel, not even over a touched pad") {
        in.touch(0, true);
        CHECK(in.noteOn(5, 36, l).who == Who::Outside);
        CHECK(in.noteOn(0, 36, l).who == Who::Finger);
        CHECK(in.noteOff(5, 36, l).who == Who::Outside);
        CHECK(in.pressure(0, 36, l).who == Who::Finger);   // the finger is still on
        CHECK(in.noteOff(0, 36, l).who == Who::Finger);
    }
    SECTION("on the pads' channel, without a touch") {
        CHECK(in.noteOn(0, 36, l).who == Who::Outside);
        CHECK(in.pressure(0, 36, l).who == Who::Outside);
        CHECK(in.noteOff(0, 36, l).who == Who::Outside);
        CHECK(in.pressure(0, 36, l).who == Who::Nobody);
    }
    SECTION("a touch that ended without a hit, or in one, counts no more") {
        in.touch(0, true);
        in.touch(0, false);
        CHECK(in.noteOn(0, 36, l).who == Who::Outside);
        in.touch(1, true);
        CHECK(in.noteOn(0, 37, l).who == Who::Finger);
        CHECK(in.noteOff(0, 37, l).who == Who::Finger);
        CHECK(in.noteOn(0, 37, l).who == Who::Outside);
    }
    SECTION("outside the pads' notes") {
        CHECK(in.noteOn(0, 35, l).who == Who::Outside);
        CHECK(in.noteOn(0, 52, l).who == Who::Outside);
        CHECK(in.noteOff(0, 52, l).who == Who::Outside);
    }
}

TEST_CASE("stm pads: an STM without PAD_TOUCH plays its pads by the channel", "[stm-pads]") {
    Stm32PadInput in;
    const auto l = link(2, false, 12);
    CHECK_FALSE(in.touches());
    CHECK(in.noteOn(2, 48, l).who == Who::Finger);
    CHECK(in.noteOff(2, 48, l).who == Who::Finger);
    CHECK(in.noteOn(0, 48, l).who == Who::Outside);
    in.touch(4, true);
    CHECK(in.touches());
}

TEST_CASE("stm pads: the channel changed under a held pad lets it go all the same", "[stm-pads]") {
    Stm32PadInput in;
    in.touch(0, true);
    CHECK(in.noteOn(0, 36, link(0, true)).who == Who::Finger);
    SECTION("the STM ends it on the old one") { CHECK(in.noteOff(0, 36, link(7, true)).who == Who::Finger); }
    SECTION("the STM ends it on the new one") { CHECK(in.noteOff(7, 36, link(7, true)).who == Who::Finger); }
}

TEST_CASE("stm pads: an outside note ends whatever Settings became meanwhile", "[stm-pads]") {
    Stm32PadInput in;
    SECTION("its channel is the pads' now") {
        CHECK(in.noteOn(5, 36, link(0, true)).who == Who::Outside);
        CHECK(in.noteOff(5, 36, link(5, true)).who == Who::Outside);
    }
    SECTION("its note is in the pads' range now") {
        CHECK(in.noteOn(0, 60, link(0, true)).who == Who::Outside);
        CHECK(in.noteOff(0, 60, link(0, true, 24)).who == Who::Outside);
    }
    SECTION("a finger's lost note-off does not eat it") {
        in.touch(0, true);
        in.noteOn(0, 36, link(0, true));
        in.takeHeld();
        CHECK(in.noteOn(0, 36, link(0, true)).who == Who::Outside);
        CHECK(in.noteOff(0, 36, link(0, true)).who == Who::Outside);
    }
}

TEST_CASE("stm pads: what is held when the link lost bytes is handed over once", "[stm-pads]") {
    Stm32PadInput in;
    const auto l = link(0, true);
    in.touch(2, true);
    in.noteOn(0, 38, l);
    in.noteOn(9, 40, l);
    in.outsideHolds(7, true);
    in.touch(5, true);   // its hit is still to come

    const auto held = in.takeHeld();
    CHECK(held.fingers == 1u << 2);
    CHECK(held.outside == 1u << 7);
    const auto again = in.takeHeld();
    CHECK(again.fingers == 0);
    CHECK(again.outside == 0);
    CHECK(in.noteOff(0, 38, l).who == Who::Nobody);   // the finger lifts after all
    CHECK(in.noteOn(0, 41, l).who == Who::Finger);
}

TEST_CASE("stm pads: settings that leave no press window", "[stm-pads]") {
    Stm32Settings s;
    CHECK(Stm32PadInput::opensWindow(s));
    s.hitMode = 1;
    CHECK(Stm32PadInput::opensWindow(s));
    s.hitMinMs = 0;
    s.hitPeakDrop = 0;
    s.hitPeakSamples = 1;
    CHECK_FALSE(Stm32PadInput::opensWindow(s));
    s.hitMode = 0;
    CHECK(Stm32PadInput::opensWindow(s));
    s.pressDebounceMs = 0;
    CHECK_FALSE(Stm32PadInput::opensWindow(s));
}
