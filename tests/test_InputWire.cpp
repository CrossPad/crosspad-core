// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <vector>

#include "crosspad/live/InputWire.hpp"

using namespace crosspad::live;

TEST_CASE("an input arrives as it was sent", "[live]")
{
    const std::vector<Input> all = {
        {InputKind::Alive}, {InputKind::Pointer, 1, 319, 239}, {InputKind::Pointer, 2, 0, 128}, {InputKind::Pointer, 0, 5, 6},
        {InputKind::Turn, 64 - 63}, {InputKind::Turn, 64 + 63}, {InputKind::Push, 1}, {InputKind::Power, 1},
        {InputKind::Pad, 15, 127}, {InputKind::Pad, 0, 0}, {InputKind::Pressure, 3, 255},
        {InputKind::Refused, (uint8_t)InputRefusal::SwitchedOff},
    };
    for (const Input& in : all) {
        uint8_t f[kInputFrame];
        REQUIRE(inputFrame(f, in) == sizeof f);
        for (size_t i = 1; i + 1 < sizeof f; ++i) REQUIRE(f[i] < 0x80);
        Input out;
        REQUIRE(parseInput(f, sizeof f, out));
        CHECK(out.kind == in.kind);
        CHECK(out.a == in.a);
        CHECK(out.b == in.b);
        CHECK(out.c == in.c);
    }
}

TEST_CASE("an input out of its range is none", "[live]")
{
    const std::vector<Input> wrong = {
        {InputKind::Pointer, 3, 0, 0}, {InputKind::Pointer, 1, 1024, 0}, {InputKind::Pointer, 1, 0, 1024}, {InputKind::Turn, 0},
        {InputKind::Push, 2}, {InputKind::Power, 2}, {InputKind::Pad, 16, 1}, {InputKind::Pad, 1, 128},
        {InputKind::Pressure, 1, 256}, {(InputKind)7}, {InputKind::Refused, 3},
    };
    uint8_t f[kInputFrame];
    Input out;
    for (const Input& in : wrong) {
        inputFrame(f, in);
        CHECK_FALSE(parseInput(f, sizeof f, out));
    }
    inputFrame(f, {InputKind::Pad, 1, 100});
    CHECK_FALSE(parseInput(f, sizeof f - 1, out));
    std::srand(1);
    for (int i = 0; i < 100000; ++i) {
        for (size_t k = 4; k < 10; ++k) f[k] = (uint8_t)std::rand();
        if (!parseInput(f, sizeof f, out)) continue;
        CHECK((out.kind != InputKind::Pad || (out.a < 16 && out.b < 128)));
    }
}
