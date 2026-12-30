// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include "crosspad/midi/WholeMessageMidiOutput.hpp"

#include <mutex>
#include <thread>
#include <vector>

using namespace crosspad;

namespace {
/// A wire whose writes are atomic, as the UART driver's are.
struct Wire : WholeMessageMidiOutput {
    std::mutex m;
    std::vector<uint8_t> bytes;
    int writes = 0;
    void write(const uint8_t* message, size_t len) override {
        std::lock_guard<std::mutex> lock(m);
        bytes.insert(bytes.end(), message, message + len);
        ++writes;
    }
};
using Bytes = std::vector<uint8_t>;
} // namespace

TEST_CASE("whole messages: the bytes of each kind, in one write", "[midi]") {
    Wire w;
    IMidiOutput& out = w;
    out.sendNoteOn(60, 15);
    CHECK(w.bytes == Bytes{0x9F, 60, 127});
    w.bytes.clear(); out.sendNoteOff(60, 3, 2);
    CHECK(w.bytes == Bytes{0x82, 60, 3});
    w.bytes.clear(); out.sendControlChange(7, 200, 0);
    CHECK(w.bytes == Bytes{0xB0, 7, 72});
    w.bytes.clear(); out.sendAftertouch(60, 5, 0);
    CHECK(w.bytes == Bytes{0xA0, 60, 5});
    w.bytes.clear(); out.sendProgramChange(9, 1);
    CHECK(w.bytes == Bytes{0xC1, 9});
    w.bytes.clear(); out.sendPitchBend(0, 0);
    CHECK(w.bytes == Bytes{0xE0, 0, 0x40});
    w.bytes.clear(); out.sendPitchBend(-8192, 0);
    CHECK(w.bytes == Bytes{0xE0, 0, 0});
    w.bytes.clear(); out.sendPitchBend(8191, 0);
    CHECK(w.bytes == Bytes{0xE0, 0x7F, 0x7F});
    CHECK(w.writes == 8);
}

TEST_CASE("whole messages: two threads' notes do not mix", "[midi]") {
    Wire w;
    auto play = [&w](uint8_t ch) { for (int i = 0; i < 20000; ++i) w.sendNoteOn(ch, ch, ch); };
    std::thread a(play, 1), b(play, 2);
    a.join();
    b.join();
    REQUIRE(w.bytes.size() == 2u * 20000 * 3);
    int torn = 0;
    for (size_t i = 0; i < w.bytes.size(); i += 3) {
        const uint8_t ch = w.bytes[i] & 0x0F;
        if (w.bytes[i] < 0x90 || w.bytes[i + 1] != ch || w.bytes[i + 2] != ch) ++torn;
    }
    CHECK(torn == 0);
}
