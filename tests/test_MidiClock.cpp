// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include "crosspad/midi/MidiClock.hpp"

#include <cmath>
#include <cstdint>
#include <utility>

using namespace crosspad;
using Catch::Matchers::WithinRel;

namespace {

constexpr double periodUs(double bpm) { return 60e6 / (24.0 * bpm); }

/// Uniform ±1 ms (what USB frames and host scheduling do to a host clock),
/// from a fixed-seed LCG so a failure reproduces.
int32_t jitterUs(uint32_t& seed) {
    seed = seed * 1664525u + 1013904223u;
    return (int32_t)(seed >> 8) % 2001 - 1000;
}

/// Feed `n` host ticks at `bpm` starting at `t0`. Returns the last tick's time.
int64_t feed(MidiClock& c, double bpm, int64_t t0, int n, bool jitter = true,
             uint32_t seed = 12345u) {
    int64_t t = t0;
    for (int i = 0; i < n; ++i) {
        t = t0 + (int64_t)std::llround(i * periodUs(bpm)) + (jitter ? jitterUs(seed) : 0);
        c.hostTick(t);
    }
    return t;
}

} // namespace

TEST_CASE("follower reads the host tempo within 0.1 %", "[midiclock]") {
    for (double bpm : {90.0, 120.0, 174.0}) {
        for (uint32_t seed : {1u, 7u, 12345u, 99991u}) {
            MidiClock c(100.0f, 0);
            feed(c, bpm, 1000, 97, true, seed);   // four beats: the full window
            REQUIRE(c.source() == MidiClock::Source::Host);
            REQUIRE_THAT(c.bpm(), WithinRel((float)bpm, 0.001f));
        }
    }
}

TEST_CASE("host released after 1 s without a tick, tempo kept", "[midiclock]") {
    MidiClock c(100.0f, 0);
    const int64_t last = feed(c, 128.0, 1000, 97, false);
    REQUIRE_FALSE(c.poll(last + MidiClock::kHostTimeoutUs - 1));
    REQUIRE(c.source() == MidiClock::Source::Host);
    REQUIRE(c.poll(last + MidiClock::kHostTimeoutUs + 1));
    REQUIRE(c.source() == MidiClock::Source::Internal);
    REQUIRE_THAT(c.bpm(), WithinRel(128.0f, 0.001f));
    REQUIRE_FALSE(c.poll(last + MidiClock::kHostTimeoutUs + 2));   // once
}

TEST_CASE("restart gap drops the old window", "[midiclock]") {
    MidiClock c(100.0f, 0);
    const int64_t last = feed(c, 120.0, 1000, 97, false);
    // DAW stopped, tempo changed, plays again 300 ms later (< 1 s timeout)
    feed(c, 90.0, last + 300000, 97, false);
    REQUIRE_THAT(c.bpm(), WithinRel(90.0f, 0.001f));
}

TEST_CASE("start keeps the host source alive until the first tick", "[midiclock]") {
    MidiClock c(100.0f, 0);
    const int64_t last = feed(c, 120.0, 1000, 49, false);
    c.hostStop(last + 10000);
    REQUIRE_FALSE(c.running());
    c.hostStart(last + 900000);                        // count-in: no tick yet
    REQUIRE(c.running());
    REQUIRE_FALSE(c.poll(last + 1500000));             // 0.6 s after FA
    REQUIRE(c.source() == MidiClock::Source::Host);
    c.hostContinue(last + 1600000);
    REQUIRE(c.running());
}

TEST_CASE("manual tempo is ignored while the host drives", "[midiclock]") {
    MidiClock c(100.0f, 0);
    feed(c, 120.0, 1000, 97, false);
    c.setBpm(80.0f, 2000000);
    REQUIRE_THAT(c.bpm(), WithinRel(120.0f, 0.001f));
}

TEST_CASE("generator is drift-free over ten minutes at 174 BPM", "[midiclock]") {
    MidiClock c(174.0f, 5000);
    const uint64_t n = 24ull * 174ull * 10ull;         // 10 minutes of ticks
    for (uint64_t i = 0; i < n; ++i) {
        const int64_t due = c.nextTickDue();
        c.internalTickSent(due + (int64_t)(i % 3) * 700);   // sent up to 1.4 ms late
    }
    const double exact = 5000.0 + (double)n * periodUs(174.0);
    REQUIRE(std::fabs((double)c.nextTickDue() - exact) < 1.0);
    REQUIRE(c.ticksOut() == n);
    REQUIRE(c.maxLateUs() == 1400);
}

TEST_CASE("a BPM change restarts the count from the next due tick", "[midiclock]") {
    MidiClock c(120.0f, 0);
    c.internalTickSent(c.nextTickDue());
    const int64_t due = c.nextTickDue();
    c.setBpm(60.0f, due - 100);
    REQUIRE(c.nextTickDue() == due);
    c.internalTickSent(due);
    REQUIRE(c.nextTickDue() == due + (int64_t)std::llround(periodUs(60.0)));
}

TEST_CASE("a late generator restarts instead of bursting", "[midiclock]") {
    MidiClock c(120.0f, 0);
    const int64_t due = c.nextTickDue();
    const int64_t now = due + 3 * (int64_t)periodUs(120.0);   // stalled three ticks
    c.internalTickSent(now);
    REQUIRE(c.nextTickDue() >= now);
}

TEST_CASE("tempo changes are published once per real change", "[midiclock]") {
    MidiClock c(120.0f, 0);
    float bpm = 0; MidiClock::Source src{};
    REQUIRE(c.takeTempoChange(bpm, src));              // initial state
    REQUIRE_FALSE(c.takeTempoChange(bpm, src));
    const int64_t last = feed(c, 120.0, 1000, 97, false);
    REQUIRE(c.takeTempoChange(bpm, src));              // source became Host
    REQUIRE(src == MidiClock::Source::Host);
    feed(c, 120.0, last + (int64_t)periodUs(120.0), 48, false);
    REQUIRE_FALSE(c.takeTempoChange(bpm, src));        // steady host: nothing new
    c.poll(last + 5000000);
    REQUIRE(c.takeTempoChange(bpm, src));              // back to Internal
    REQUIRE(src == MidiClock::Source::Internal);
}

TEST_CASE("BPM is clamped to 20..300", "[midiclock]") {
    MidiClock c(1000.0f, 0);
    REQUIRE(c.bpm() == MidiClock::kMaxBpm);
    c.setBpm(std::nanf(""), 0);
    REQUIRE(c.bpm() == MidiClock::kMinBpm);
}

TEST_CASE("stop, pause, start at a new tempo drops the old window", "[midiclock]") {
    MidiClock c(100.0f, 0);
    const int64_t last = feed(c, 120.0, 1000, 97, false);
    c.hostStop(last + 10000);
    c.hostStart(last + 500000);                        // FA refreshes the host, not the tick gap
    feed(c, 90.0, last + 510000, 25, false);
    REQUIRE_THAT(c.bpm(), WithinRel(90.0f, 0.001f));
}

TEST_CASE("a count-in longer than 1 s keeps the host source", "[midiclock]") {
    MidiClock c(100.0f, 0);
    const int64_t last = feed(c, 120.0, 1000, 97, false);
    c.hostStop(last + 10000);
    c.hostStart(last + 20000);
    REQUIRE_FALSE(c.poll(last + 20000 + 3000000));     // 3 s after FA, no tick yet
    REQUIRE(c.source() == MidiClock::Source::Host);
    REQUIRE(c.poll(last + 20000 + MidiClock::kCountInTimeoutUs + 1));
}

TEST_CASE("a stall shows in maxLateUs and the restart counter", "[midiclock]") {
    MidiClock c(120.0f, 0);
    const int64_t due = c.nextTickDue();
    const int64_t late = 3 * (int64_t)periodUs(120.0);
    c.internalTickSent(due + late);
    REQUIRE(c.maxLateUs() == late);
    REQUIRE(c.restarts() == 1);
}

TEST_CASE("the device's own start puts tick 0 on the click", "[midiclock]") {
    MidiClock c(120.0f, 0);
    c.internalTickSent(c.nextTickDue());
    c.internalStart(123456);
    REQUIRE(c.running());
    REQUIRE(c.nextTickDue() == 123456);
    c.internalStop(200000);
    REQUIRE_FALSE(c.running());
}

TEST_CASE("the device's own start is ignored while the host drives", "[midiclock]") {
    MidiClock c(120.0f, 0);
    feed(c, 120.0, 1000, 97, false);
    const int64_t due = c.nextTickDue();
    c.internalStart(5000000);
    REQUIRE(c.nextTickDue() == due);
}

namespace {
using Mode = MidiClock::Mode;
using Port = MidiClock::Port;
using Src  = MidiClock::Source;

int64_t feedOn(MidiClock& c, Port port, double bpm, int64_t t0, int n) {
    int64_t t = t0;
    for (int i = 0; i < n; ++i) {
        t = t0 + (int64_t)std::llround(i * periodUs(bpm));
        c.hostTick(t, port);
    }
    return t;
}
} // namespace

TEST_CASE("clock source: AUTO follows the USB host only, as before the setting", "[midiclock][source]") {
    MidiClock c(100.0f, 0);
    REQUIRE(c.mode() == Mode::Auto);
    REQUIRE(c.fallbackUs() == MidiClock::kHostTimeoutUs);
    REQUIRE_FALSE(c.hostTick(1000, Port::MidiIn));     // a synth on the TRS jack does not take over
    REQUIRE_FALSE(c.hostTick(1000, Port::Ble));
    REQUIRE(c.source() == Src::Internal);
    REQUIRE(c.ticksIn() == 0);
    feedOn(c, Port::Usb, 120.0, 1000, 97);
    REQUIRE(c.source() == Src::Host);
    REQUIRE(c.hostPort() == Port::Usb);
}

TEST_CASE("clock source: INTERNAL is master and ignores every input", "[midiclock][source]") {
    MidiClock c(100.0f, 0);
    c.setMode(Mode::Internal, MidiClock::kHostTimeoutUs, 0);
    for (Port p : {Port::Usb, Port::MidiIn, Port::Ble}) {
        REQUIRE_FALSE(c.hostTick(1000, p));
        REQUIRE_FALSE(c.hostStart(1000, p));
        REQUIRE_FALSE(c.hostStop(1000, p));
    }
    REQUIRE(c.source() == Src::Internal);
    REQUIRE_FALSE(c.running());
    c.setBpm(90.0f, 2000);                               // the device's own tempo still applies
    REQUIRE(c.bpm() == 90.0f);
}

TEST_CASE("clock source: switching to INTERNAL lets go of a driving host at once", "[midiclock][source]") {
    MidiClock c(100.0f, 0);
    const int64_t last = feedOn(c, Port::Usb, 128.0, 1000, 97);
    REQUIRE(c.source() == Src::Host);
    c.setMode(Mode::Internal, MidiClock::kHostTimeoutUs, last + 1);
    REQUIRE(c.source() == Src::Internal);
    REQUIRE_THAT(c.bpm(), WithinRel(128.0f, 0.001f)); // the last tempo kept
    REQUIRE(c.nextTickDue() == last + 1);              // the generator starts now
}

TEST_CASE("clock source: MIDI IN and BLE follow their own input only", "[midiclock][source]") {
    for (auto [mode, port] : {std::pair{Mode::MidiIn, Port::MidiIn}, std::pair{Mode::Ble, Port::Ble}}) {
        MidiClock c(100.0f, 0);
        c.setMode(mode, MidiClock::kHostTimeoutUs, 0);
        REQUIRE_FALSE(c.hostTick(1000, Port::Usb));    // the DAW is not the clock now
        feedOn(c, port, 140.0, 1000, 97);
        REQUIRE(c.source() == Src::Host);
        REQUIRE(c.hostPort() == port);
        REQUIRE_THAT(c.bpm(), WithinRel(140.0f, 0.001f));
        REQUIRE(c.hostStart(5000000, port));
        REQUIRE(c.running());
    }
}

TEST_CASE("clock source: the fallback time decides when the device takes over", "[midiclock][source]") {
    MidiClock c(100.0f, 0);
    c.setMode(Mode::MidiIn, MidiClock::fallbackUsAt(2), 0);   // 5 s
    REQUIRE(c.source() == Src::Internal);                      // no clock yet: its own
    const int64_t last = feedOn(c, Port::MidiIn, 120.0, 1000, 97);
    REQUIRE_FALSE(c.poll(last + 4000000));
    REQUIRE(c.source() == Src::Host);
    REQUIRE(c.poll(last + 5000001));
    REQUIRE(c.source() == Src::Internal);
    REQUIRE_THAT(c.bpm(), WithinRel(120.0f, 0.001f));
}

TEST_CASE("clock source: fallback NEVER waits for the source instead of taking over", "[midiclock][source]") {
    MidiClock c(100.0f, 0);
    c.setMode(Mode::Usb, MidiClock::kNever, 0);
    REQUIRE(c.source() == Src::Waiting);                       // nothing generated before the host speaks
    c.internalStart(1000);
    REQUIRE_FALSE(c.running());                                // the own click does not start the clock
    const int64_t last = feedOn(c, Port::Usb, 120.0, 1000, 97);
    REQUIRE(c.source() == Src::Host);
    REQUIRE_FALSE(c.poll(last + 60000000));                    // a minute: never hands over
    REQUIRE(c.source() == Src::Waiting);                       // but stops counting as present
    REQUIRE_THAT(c.bpm(), WithinRel(120.0f, 0.001f));
    c.setBpm(90.0f, last + 60000001);                          // the tempo is editable again
    REQUIRE(c.bpm() == 90.0f);
    feedOn(c, Port::Usb, 120.0, last + 61000000, 97);          // and the host takes it back
    REQUIRE(c.source() == Src::Host);
}

TEST_CASE("clock source: a fallback NEVER in AUTO keeps the device master until a host comes", "[midiclock][source]") {
    MidiClock c(100.0f, 0);
    c.setMode(Mode::Auto, MidiClock::kNever, 0);
    REQUIRE(c.source() == Src::Internal);
    const int64_t last = feedOn(c, Port::Usb, 120.0, 1000, 97);
    c.poll(last + 2000000);
    REQUIRE(c.source() == Src::Waiting);
}

TEST_CASE("clock source: a source that drives keeps driving when only the fallback changes", "[midiclock][source]") {
    MidiClock c(100.0f, 0);
    const int64_t last = feedOn(c, Port::Usb, 120.0, 1000, 97);
    c.setMode(Mode::Usb, MidiClock::fallbackUsAt(3), last);
    REQUIRE(c.source() == Src::Host);
    c.setMode(Mode::Ble, MidiClock::fallbackUsAt(3), last);   // another input: USB lets go
    REQUIRE(c.source() == Src::Internal);
}

TEST_CASE("clock source: a source that lets go takes its transport with it", "[midiclock][source]") {
    MidiClock c(100.0f, 0);
    REQUIRE(c.hostStart(1000, Port::Usb));
    const int64_t last = feedOn(c, Port::Usb, 120.0, 2000, 97);
    REQUIRE(c.running());
    REQUIRE(c.setMode(Mode::Internal, MidiClock::kHostTimeoutUs, last + 1));   // stopped: the platform sends FC
    REQUIRE(c.source() == Src::Internal);
    REQUIRE_FALSE(c.running());                        // nothing started the device's own transport
    REQUIRE_FALSE(c.setMode(Mode::Internal, MidiClock::kHostTimeoutUs, last + 2));   // no change, no stop

    c.internalStart(last + 3);
    REQUIRE(c.running());
    REQUIRE(c.setMode(Mode::Usb, MidiClock::kNever, last + 4));   // Waiting: the device's own clock stops
    REQUIRE(c.source() == Src::Waiting);
    REQUIRE_FALSE(c.running());
}

TEST_CASE("clock source: a fixed input gone silent with NEVER is not left running", "[midiclock][source]") {
    MidiClock c(100.0f, 0);
    c.setMode(Mode::Usb, MidiClock::kNever, 0);
    REQUIRE(c.hostStart(1000, Port::Usb));
    const int64_t last = feedOn(c, Port::Usb, 120.0, 2000, 97);
    REQUIRE(c.running());
    REQUIRE_FALSE(c.poll(last + 2000000));             // the cable pulled
    REQUIRE(c.source() == Src::Waiting);
    REQUIRE_FALSE(c.running());
    c.internalStart(last + 2000001);                   // still no clock of its own while Waiting
    REQUIRE_FALSE(c.running());
    c.internalStop(last + 2000002);                    // and a stop is harmless
    REQUIRE_FALSE(c.running());
}

TEST_CASE("the one-argument host calls are the USB host's, as before the ports", "[midiclock][source]") {
    void (MidiClock::*start)(int64_t) = &MidiClock::hostStart;   // a platform may hold these
    void (MidiClock::*stop)(int64_t)  = &MidiClock::hostStop;
    MidiClock c(100.0f, 0);
    (c.*start)(1000);
    REQUIRE(c.running());
    REQUIRE(c.hostPort() == Port::Usb);
    (c.*stop)(2000);
    REQUIRE_FALSE(c.running());
    c.setMode(Mode::Internal, MidiClock::kHostTimeoutUs, 3000);
    c.hostStart(4000);                                  // INTERNAL ignores the USB host here too
    REQUIRE_FALSE(c.running());
}

TEST_CASE("clock source: unknown setting values fall back to safe ones", "[midiclock][source]") {
    REQUIRE(MidiClock::fallbackUsAt(200) == MidiClock::kFallbackUs[0]);
    REQUIRE(MidiClock::fallbackUsAt(MidiClock::kFallbackCount - 1) == MidiClock::kNever);
    MidiClock c(100.0f, 0);
    c.setMode((Mode)42, MidiClock::kHostTimeoutUs, 0);
    REQUIRE(c.mode() == Mode::Auto);
}

TEST_CASE("the integer fit keeps its precision after days of uptime", "[midiclock]") {
    const int64_t days = 3ll * 86400ll * 1000000ll;    // esp_timer time is absolute
    for (double bpm : {90.0, 174.0}) {
        MidiClock c(100.0f, days);
        feed(c, bpm, days, 97, true, 4242u);
        REQUIRE_THAT(c.bpm(), WithinRel((float)bpm, 0.001f));
    }
}
