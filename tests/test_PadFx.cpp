// SPDX-License-Identifier: GPL-3.0-or-later
//
// Pads that are effects: which are on, what they do to the sound, and that
// none is left on or clicks when it goes.
#include <catch2/catch_test_macros.hpp>

#include "crosspad/kit/KitInfo.hpp"
#include "crosspad/sampler/KitTake.hpp"
#include "crosspad/sampler/PadFx.hpp"
#include "../src/kit/KitJsonParser.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <vector>

using crosspad::PadFx;
using crosspad::PadFxChain;
using crosspad::PadFxState;
using crosspad::PadFxType;

namespace {

constexpr float kRate = 44100.0f;
constexpr uint32_t kBlock = 64;

/// The chain as the board runs it: 64 frames at a time, only while busy().
struct Rig {
    PadFxChain fx;
    std::vector<float> mem;
    double t = 0.0;

    Rig()
    {
        // Garbage, not zeros: the chain must not need a cleared buffer.
        mem.assign(PadFxChain::floatsFor(44100), 0.9f);
        fx.setRate(44100);
        fx.attach(mem.data(), static_cast<uint32_t>(mem.size()));
    }

    /// Left channel of @p sec seconds of @p in (a function of the time), run through.
    template <typename F>
    std::vector<float> run(float sec, F in)
    {
        std::vector<float> out;
        const auto blocks = static_cast<uint32_t>(sec * kRate / kBlock);
        for (uint32_t b = 0; b < blocks; ++b) {
            float io[2 * kBlock];
            for (uint32_t i = 0; i < kBlock; ++i, t += 1.0 / kRate) io[2 * i] = io[2 * i + 1] = in(t);
            if (fx.busy()) fx.process(io, kBlock);
            for (uint32_t i = 0; i < kBlock; ++i) out.push_back(io[2 * i]);
        }
        return out;
    }
    void on(PadFxType t)  { fx.set(PadFx::defaults(t), true); }
    void off(PadFxType t) { fx.set(PadFx::defaults(t), false); }
};

auto tone(double hz, float level = 0.5f)
{
    return [=](double t) { return level * static_cast<float>(std::sin(2.0 * 3.14159265358979 * hz * t)); };
}
float silence(double) { return 0.0f; }

float peak(const std::vector<float>& v, size_t from = 0, size_t to = SIZE_MAX)
{
    float p = 0.0f;
    for (size_t i = from; i < std::min(to, v.size()); ++i) p = std::max(p, std::fabs(v[i]));
    return p;
}
float db(float x) { return 20.0f * std::log10(std::max(x, 1e-9f)); }

/// The biggest step between two samples: a click shows as one.
float step(const std::vector<float>& v)
{
    float s = 0.0f;
    for (size_t i = 1; i < v.size(); ++i) s = std::max(s, std::fabs(v[i] - v[i - 1]));
    return s;
}

/// Upward zero crossings per second in v[from, to).
float pitch(const std::vector<float>& v, size_t from, size_t to)
{
    int n = 0;
    for (size_t i = from + 1; i < to; ++i) n += v[i - 1] < 0.0f && v[i] >= 0.0f;
    return n * kRate / static_cast<float>(to - from);
}

crosspad::KitInfo parseKit(const std::string& json)
{
    JsonDocument doc;
    REQUIRE(deserializeJson(doc, json) == DeserializationError::Ok);
    crosspad::KitInfo kit;
    REQUIRE(crosspad::kit_parse_metadata(kit, doc));
    REQUIRE(crosspad::kit_parse_pads(kit, doc));
    return kit;
}

} // namespace

// ── Which are on ─────────────────────────────────────────────────────────────

TEST_CASE("PadFx: a toggle pad goes on with one hit and off with the next", "[padfx][role]")
{
    PadFxState s;
    const PadFx lp = PadFx::defaults(PadFxType::LowPass);
    CHECK(s.press(12, lp));
    CHECK_FALSE(s.release(12));          // letting go changes nothing
    CHECK(s.on(12));
    CHECK(s.typeOn(PadFxType::LowPass));
    CHECK_FALSE(s.press(12, lp));
    CHECK_FALSE(s.release(12));
    CHECK_FALSE(s.on(12));
    CHECK_FALSE(s.typeOn(PadFxType::LowPass));
}

TEST_CASE("PadFx: a hold pad is on while held", "[padfx][role]")
{
    PadFxState s;
    const PadFx d = PadFx::defaults(PadFxType::Delay);
    CHECK(s.press(13, d));
    CHECK(s.press(13, d));               // hit twice without a release: still on
    CHECK(s.on(13));
    CHECK(s.release(13));
    CHECK_FALSE(s.on(13));
    CHECK_FALSE(s.release(13));          // a release with no press is nobody's
}

TEST_CASE("PadFx: two pads with the same effect: on until both are off", "[padfx][role]")
{
    PadFxState s;
    const PadFx d = PadFx::defaults(PadFxType::Delay);
    s.press(1, d);
    s.press(2, d);
    s.release(1);
    CHECK(s.typeOn(PadFxType::Delay));
    s.release(2);
    CHECK_FALSE(s.typeOn(PadFxType::Delay));
}

TEST_CASE("PadFx: clear lets go of everything, and the late release is harmless", "[padfx][role]")
{
    PadFxState s;
    s.press(12, PadFx::defaults(PadFxType::LowPass));
    s.press(14, PadFx::defaults(PadFxType::TapeStop));
    CHECK(s.clear() == ((1u << 12) | (1u << 14)));
    for (uint8_t p = 0; p < 16; ++p) CHECK_FALSE(s.on(p));
    CHECK_FALSE(s.release(14));          // the finger leaves after the kit changed
    CHECK(s.press(12, PadFx::defaults(PadFxType::LowPass)));   // the next hit is an "on" again
}

// ── The sound ────────────────────────────────────────────────────────────────

TEST_CASE("PadFx: with nothing on the sound is not touched", "[padfx][dsp]")
{
    Rig r;
    CHECK_FALSE(r.fx.busy());
    r.on(PadFxType::LowPass);
    r.on(PadFxType::HighPass);
    r.run(0.6f, tone(1000));
    r.off(PadFxType::LowPass);
    r.off(PadFxType::HighPass);
    r.run(0.6f, tone(1000));
    REQUIRE_FALSE(r.fx.busy());          // open again: out of the way, not "nearly open"
    const auto in = tone(1000);
    double t = r.t;
    const auto out = r.run(0.1f, in);
    for (float v : out) { REQUIRE(v == in(t)); t += 1.0 / kRate; }
}

TEST_CASE("PadFx: low pass closes and opens, without a click", "[padfx][dsp]")
{
    for (const double hz : {100.0, 8000.0}) {
        Rig r;
        const float before = peak(r.run(0.2f, tone(hz)));
        r.on(PadFxType::LowPass);
        const auto closing = r.run(0.6f, tone(hz));
        const float closed = peak(r.run(0.2f, tone(hz)));
        r.off(PadFxType::LowPass);
        const auto opening = r.run(0.6f, tone(hz));
        const float after = peak(r.run(0.2f, tone(hz)));
        INFO(hz << " Hz: closed " << db(closed / before) << " dB");
        if (hz < 500.0) CHECK(std::fabs(db(closed / before)) < 1.0f);
        else            CHECK(db(closed / before) < -40.0f);
        CHECK(std::fabs(db(after / before)) < 0.1f);
        // Never steeper than the tone itself (its own step, a little over for the sweep).
        const float own = 2.0f * 3.14159265f * static_cast<float>(hz) / kRate * 0.5f;
        CHECK(step(closing) < own * 1.15f);
        CHECK(step(opening) < own * 1.15f);
    }
}

TEST_CASE("PadFx: high pass takes the bass out and gives it back", "[padfx][dsp]")
{
    for (const double hz : {60.0, 5000.0}) {
        Rig r;
        const float before = peak(r.run(0.2f, tone(hz)));
        r.on(PadFxType::HighPass);
        const auto in = r.run(0.5f, tone(hz));
        const float cut = peak(r.run(0.2f, tone(hz)));
        r.off(PadFxType::HighPass);
        r.run(0.5f, tone(hz));
        const float after = peak(r.run(0.2f, tone(hz)));
        INFO(hz << " Hz: cut " << db(cut / before) << " dB");
        if (hz < 400.0) CHECK(db(cut / before) < -30.0f);
        else            CHECK(std::fabs(db(cut / before)) < 1.0f);
        CHECK(std::fabs(db(after / before)) < 0.1f);
        CHECK(step(in) < 2.0f * 3.14159265f * static_cast<float>(hz) / kRate * 0.5f * 1.2f);
    }
}

TEST_CASE("PadFx: delay repeats at its time while held, then dies away", "[padfx][dsp]")
{
    Rig r;
    r.on(PadFxType::Delay);
    // One 5 ms burst, 20 ms in.
    const auto burst = [](double t) { return t > 0.02 && t < 0.025 ? tone(1000, 0.8f)(t) : 0.0f; };
    const auto held = r.run(2.0f, burst);
    const auto at = [&](int k) { return static_cast<size_t>((0.02 + 0.375 * k) * kRate); };
    float was = peak(held, at(0), at(0) + 400);
    for (int k = 1; k <= 4; ++k) {
        const float e = peak(held, at(k) - 50, at(k) + 400);
        const float gap = peak(held, at(k) + 4000, at(k) + 8000);
        INFO("echo " << k << ": " << db(e) << " dBFS, gap " << db(gap));
        CHECK(e > 0.4f * was);           // high feedback: each one nearly as loud
        CHECK(gap < 0.02f * e);
        was = e;
    }
    r.off(PadFxType::Delay);
    const auto tail = r.run(6.0f, silence);
    CHECK(peak(tail, 0, 20000) > 0.05f);                          // it rings on ...
    CHECK(peak(tail, tail.size() - 4000) < 1e-3f);                // ... and ends
    CHECK_FALSE(r.fx.busy());
}

TEST_CASE("PadFx: after letting go nothing new goes into the delay", "[padfx][dsp]")
{
    Rig r;
    r.on(PadFxType::Delay);
    r.run(0.5f, silence);
    r.off(PadFxType::Delay);
    r.run(0.05f, silence);
    r.run(0.1f, tone(500));
    CHECK(peak(r.run(1.0f, silence)) < 1e-3f);
}

TEST_CASE("PadFx: the delay stays bounded however long and loud it is held", "[padfx][dsp]")
{
    Rig r;
    PadFx d = PadFx::defaults(PadFxType::Delay);
    d.feedback = 255;                    // a broken kit: clamped
    d.wet = 255;
    r.fx.set(d, true);
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> noise(-2.0f, 2.0f);   // twice full scale
    const auto out = r.run(20.0f, [&](double) { return noise(rng); });
    CHECK(peak(out) <= 3.0f);            // the input's 2 and the loop's 1 at most
    for (float v : out) REQUIRE(std::isfinite(v));
    r.fx.set(d, false);
    r.run(8.0f, silence);
    CHECK_FALSE(r.fx.busy());
}

TEST_CASE("PadFx: tape stop falls in pitch to silence, and lets go without a click", "[padfx][dsp]")
{
    Rig r;
    r.run(0.1f, tone(1000));
    r.on(PadFxType::TapeStop);
    const auto stop = r.run(1.2f, tone(1000));
    const auto ms = [](int m) { return static_cast<size_t>(m * kRate / 1000); };
    const float p0 = pitch(stop, 0, ms(100)), p1 = pitch(stop, ms(300), ms(400)), p2 = pitch(stop, ms(600), ms(700));
    INFO("pitch " << p0 << " " << p1 << " " << p2);
    CHECK(p0 > 900.0f);
    CHECK((p1 > 500.0f && p1 < 700.0f));
    CHECK((p2 > 200.0f && p2 < 350.0f));
    CHECK(peak(stop, ms(910)) == 0.0f);
    const float own = 2.0f * 3.14159265f * 1000.0f / kRate * 0.5f;
    CHECK(step(stop) < own * 1.05f);     // starting it is seamless too

    r.off(PadFxType::TapeStop);
    const auto back = r.run(0.2f, tone(1000));
    CHECK(step(back) < own * 1.2f);
    CHECK_FALSE(r.fx.busy());
    CHECK(std::fabs(pitch(back, ms(50), ms(150)) - 1000.0f) < 15.0f);
}

TEST_CASE("PadFx: a tape stop hit again while it lets go does not click", "[padfx][dsp]")
{
    Rig r;
    std::vector<float> all;
    const auto add = [&](const std::vector<float>& v) { all.insert(all.end(), v.begin(), v.end()); };
    for (int k = 0; k < 20; ++k) {
        r.on(PadFxType::TapeStop);
        add(r.run(0.030f + 0.007f * k, tone(300)));
        r.off(PadFxType::TapeStop);
        add(r.run(0.004f, tone(300)));   // shorter than the way back
    }
    // Two copies of the tone crossfaded over 15 ms: no steeper than twice its slope.
    CHECK(step(all) < 2.0f * 2.0f * 3.14159265f * 300.0f / kRate * 0.5f);
    add(r.run(0.1f, tone(300)));
    CHECK_FALSE(r.fx.busy());
}

TEST_CASE("PadFx: a 4 s low pass glides evenly, turns round where it is, and ends out of the way", "[padfx][dsp]")
{
    PadFx lp = PadFx::defaults(PadFxType::LowPass);
    lp.ms = 4000;
    {
        PadFx c = lp;
        c.clamp();
        REQUIRE(c == lp);                // a kit may ask for it
    }
    // 18 kHz to 500 Hz in even steps of pitch: when the cutoff passes a tone, it is 1/k = 0.77 (-2.3 dB) of itself.
    for (const double hz : {8000.0, 3000.0, 1000.0}) {
        const double due = 4.0 * std::log(18000.0 / hz) / std::log(18000.0 / 500.0);
        const auto passes = [&](const std::vector<float>& v, bool down) {
            const auto w = static_cast<size_t>(0.01 * kRate);
            for (size_t i = 0; i + w < v.size(); i += w) {
                const bool under = peak(v, i, i + w) < 0.5f * 0.77f;
                if (under == down) return static_cast<double>(i) / kRate;
            }
            return -1.0;
        };
        Rig r;
        const float own = 2.0f * 3.14159265f * static_cast<float>(hz) / kRate * 0.5f;
        r.fx.set(lp, true);
        const auto closing = r.run(4.1f, tone(hz));
        r.fx.set(lp, false);
        const auto opening = r.run(3.9f, tone(hz));
        CHECK(r.fx.busy());              // not there yet: opening takes the 4 s too
        r.run(0.15f, tone(hz));
        CHECK_FALSE(r.fx.busy());
        INFO(hz << " Hz: due " << due << " s, closing " << passes(closing, true) << ", opening " << passes(opening, false));
        CHECK(std::fabs(passes(closing, true) - due) < 0.12);
        CHECK(std::fabs(passes(opening, false) - (4.0 - due)) < 0.12);
        CHECK(step(closing) < own * 1.05f);
        CHECK(step(opening) < own * 1.05f);
    }
    // Pressed again after 1.5 s: open again 1.5 s later, the level never jumping on the way.
    Rig r;
    r.fx.set(lp, true);
    auto all = r.run(1.5f, tone(3000));
    const float turn = peak(all, all.size() - 441);
    r.fx.set(lp, false);
    const auto back = r.run(1.4f, tone(3000));
    CHECK(std::fabs(db(peak(back, 0, 441) / turn)) < 0.3f);
    CHECK(r.fx.busy());
    all.insert(all.end(), back.begin(), back.end());
    const auto end = r.run(0.2f, tone(3000));
    all.insert(all.end(), end.begin(), end.end());
    CHECK_FALSE(r.fx.busy());
    CHECK(step(all) < 2.0f * 3.14159265f * 3000.0f / kRate * 0.5f * 1.05f);
}

TEST_CASE("PadFx: a tape stop of 450 ms stands after 450 ms, and lets go as fast as any", "[padfx][dsp]")
{
    Rig r;
    PadFx ts = PadFx::defaults(PadFxType::TapeStop);
    ts.ms = 450;
    r.run(0.1f, tone(1000));
    r.fx.set(ts, true);
    const auto stop = r.run(0.6f, tone(1000));
    const auto ms = [](int m) { return static_cast<size_t>(m * kRate / 1000); };
    const float mid = pitch(stop, ms(175), ms(275));
    INFO("half way " << mid << " Hz");
    CHECK((mid > 450.0f && mid < 550.0f));
    CHECK(peak(stop, ms(400), ms(440)) > 0.0f);
    CHECK(peak(stop, ms(452)) == 0.0f);
    const float own = 2.0f * 3.14159265f * 1000.0f / kRate * 0.5f;
    CHECK(step(stop) < own * 1.05f);
    r.fx.set(ts, false);
    const auto back = r.run(0.1f, tone(1000));
    CHECK(step(back) < own * 1.2f);
    CHECK(std::fabs(peak(back, ms(17), ms(40)) - 0.5f) < 0.01f);   // the 15 ms back do not follow the run-down
    CHECK_FALSE(r.fx.busy());
}
TEST_CASE("PadFx: a kill ends everything in a few ms, and the next use is clean", "[padfx][dsp]")
{
    Rig r;
    for (auto t : {PadFxType::LowPass, PadFxType::HighPass, PadFxType::Delay, PadFxType::TapeStop}) r.on(t);
    r.run(0.7f, tone(400));
    r.fx.kill();
    const auto out = r.run(0.02f, tone(400));
    CHECK_FALSE(r.fx.busy());
    CHECK(step(out) < 0.06f);
    r.on(PadFxType::Delay);
    CHECK(peak(r.run(1.0f, silence)) == 0.0f);   // no echo of what was before
}

TEST_CASE("PadFx: without memory the filters work and the rest does nothing", "[padfx][dsp]")
{
    Rig r;
    r.on(PadFxType::Delay);
    r.on(PadFxType::TapeStop);
    r.run(0.1f, tone(8000));
    CHECK(r.fx.detach() == r.mem.data());
    CHECK_FALSE(r.fx.inUse());
    r.on(PadFxType::LowPass);
    r.run(0.6f, tone(8000));
    CHECK(db(peak(r.run(0.2f, tone(8000))) / 0.5f) < -40.0f);
    const auto in = tone(100);
    CHECK(peak(r.run(0.2f, in)) > 0.45f);        // not stopped by a tape that has none
}

TEST_CASE("PadFx: memory taken away and given back under a running effect starts it clean", "[padfx][dsp]")
{
    // The engine released while an echo rings (a song that lets the kit go):
    // no block is rendered until the next kit, which brings other memory.
    for (PadFxType type : {PadFxType::Delay, PadFxType::TapeStop}) {
        Rig r;
        r.on(type);
        r.run(0.7f, tone(440));
        r.fx.kill();
        REQUIRE(r.fx.detach() == r.mem.data());
        std::vector<float> other(r.mem.size(), std::numeric_limits<float>::quiet_NaN());
        r.fx.attach(other.data(), static_cast<uint32_t>(other.size()));
        const auto out = r.run(0.1f, silence);
        CHECK(std::all_of(out.begin(), out.end(), [](float v) { return std::isfinite(v); }));
        CHECK(peak(out) == 0.0f);
    }
}

TEST_CASE("PadFx: a rate that changes under a tape stop stays inside the memory", "[padfx][dsp]")
{
    Rig r;
    const size_t mine = r.mem.size();
    r.fx.detach();
    r.mem.resize(mine + 16384, 123.0f);          // past the end: not the chain's
    r.fx.attach(r.mem.data(), static_cast<uint32_t>(mine));
    PadFx stop = PadFx::defaults(PadFxType::TapeStop);
    stop.ms = 1200;
    r.fx.set(stop, true);
    r.run(1.16f, tone(440));
    r.fx.setRate(48000);
    r.run(0.1f, tone(440));
    CHECK(std::all_of(r.mem.begin() + mine, r.mem.end(), [](float v) { return v == 123.0f; }));
}

TEST_CASE("PadFx: only the delay and the tape stop want memory", "[padfx][role]")
{
    CHECK_FALSE(PadFx().wantsMemory());
    CHECK_FALSE(PadFx::defaults(PadFxType::LowPass).wantsMemory());
    CHECK_FALSE(PadFx::defaults(PadFxType::HighPass).wantsMemory());
    CHECK(PadFx::defaults(PadFxType::Delay).wantsMemory());
    CHECK(PadFx::defaults(PadFxType::TapeStop).wantsMemory());
}

// ── kit.json ─────────────────────────────────────────────────────────────────

TEST_CASE("PadFx: kit.json gives a pad an effect, and it is written back", "[padfx][kit]")
{
    const auto kit = parseKit(R"({ "name": "P", "pads": [
        { "source": "fx", "fx": { "type": "lowpass" } },
        { "source": "fx", "fx": { "type": "delay", "mode": "toggle", "ms": 9000, "feedback": 500, "wet": 60 } },
        { "source": "fx", "fx": { "type": "reverb" } },
        { "samples": ["a.wav"], "fx": { "type": "tapestop" } },
        { "samples": ["b.wav"] },
        { "source": "fx", "samples": ["c.wav"], "fx": { "type": "tapestop", "ms": 700 } }
      ]})");
    CHECK(kit.pads[0].fx == PadFx::defaults(PadFxType::LowPass));
    CHECK(kit.pads[1].fx.toggle);
    CHECK(kit.pads[1].fx.ms == 600);
    CHECK(kit.pads[1].fx.feedback == 95);
    CHECK(kit.pads[1].fx.wet == 60);
    CHECK_FALSE(kit.pads[2].fx.any());           // an effect this version does not know
    CHECK_FALSE(kit.pads[3].fx.any());           // the pad plays its sample
    CHECK_FALSE(kit.pads[4].fx.any());
    CHECK(kit.pads[5].fx.ms == 700);

    JsonDocument doc;
    REQUIRE(crosspad::kit_serialize(kit, doc));
    CHECK(doc["pads"][4]["fx"].isNull());        // a plain pad is written as before
    CHECK(doc["pads"][4]["source"].isNull());
    std::string text;
    serializeJson(doc, text);
    const auto again = parseKit(text);
    for (int i = 0; i < 6; ++i) CHECK(again.pads[i].fx == kit.pads[i].fx);
}

TEST_CASE("PadFx: the engine gets nothing to play for an effect pad", "[padfx][kit]")
{
    const auto kit = parseKit(R"({ "name": "P", "pads": [
        { "source": "fx", "samples": ["c.wav"], "fx": { "type": "tapestop" } },
        { "samples": ["b.wav"] } ]})");
    auto spec = std::make_unique<crosspad::TakeSpec>();
    REQUIRE(crosspad::buildTakeSpec(kit, 0, *spec));
    CHECK(spec->pads[0].layerCount == 0);
    CHECK_FALSE(spec->pads[0].synth);
    CHECK(spec->pads[1].layerCount == 1);
}
