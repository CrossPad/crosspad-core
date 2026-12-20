// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include "../src/kit/KitJsonParser.hpp"
#include "crosspad/sampler/KitTake.hpp"
#include "crosspad/sampler/SamplerEngine.hpp"
#include "crosspad/synth/DrumSynth.hpp"

#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

using crosspad::DrumFilter;
using crosspad::DrumPreset;
using crosspad::DrumSynthParams;
using crosspad::DrumVoice;
using crosspad::DrumWave;

namespace {

constexpr uint32_t kRate = 44100;

/// The whole hit, mono, up to @p maxFrames.
std::vector<float> renderHit(const DrumSynthParams& p, float semis = 0.0f, uint32_t maxFrames = kRate * 6,
                             uint32_t seed = 1234)
{
    DrumVoice v;
    v.start(p, kRate, semis, seed);
    std::vector<float> out;
    while (!v.finished() && out.size() < maxFrames) out.push_back(v.next());
    return out;
}

float peakOf(const std::vector<float>& x, size_t from = 0, size_t to = SIZE_MAX)
{
    float pk = 0.0f;
    for (size_t i = from; i < x.size() && i < to; ++i) pk = std::max(pk, std::fabs(x[i]));
    return pk;
}

/// Upward zero crossings in [from, to): twice that over the span's seconds is
/// not needed -- the count alone compares two spans of one hit.
int crossings(const std::vector<float>& x, size_t from, size_t to)
{
    int n = 0;
    for (size_t i = from + 1; i < to && i < x.size(); ++i) {
        if (x[i - 1] < 0.0f && x[i] >= 0.0f) ++n;
    }
    return n;
}

} // namespace

TEST_CASE("DrumSynth: every preset sounds, stays finite and bounded, and ends by itself", "[audio][drumsynth]") {
    for (uint8_t i = 0; i < static_cast<uint8_t>(DrumPreset::Count); ++i) {
        const auto preset = static_cast<DrumPreset>(i);
        INFO(crosspad::drumPresetName(preset));
        const auto hit = renderHit(DrumSynthParams::fromPreset(preset));
        REQUIRE(hit.size() > kRate / 100);          // longer than 10 ms
        REQUIRE(hit.size() < kRate * 6);            // and over by itself
        for (float s : hit) REQUIRE(std::isfinite(s));
        const float pk = peakOf(hit);
        CHECK(pk > 0.1f);
        CHECK(pk < 2.0f);
        // Its last 10 ms are close to silence: it decayed, it was not cut.
        CHECK(peakOf(hit, hit.size() - kRate / 100) < 0.01f);
    }
}

TEST_CASE("DrumSynth: a kick's pitch falls from above its tone to its tone", "[audio][drumsynth]") {
    DrumSynthParams p = DrumSynthParams::fromPreset(DrumPreset::Kick);
    p.noiseLevel = 0;
    p.drive = 0;
    const auto hit = renderHit(p);
    const size_t span = kRate / 10;                 // 100 ms
    REQUIRE(hit.size() > 3 * span);
    // Settled: about 50 Hz -> ~5 cycles in 100 ms.
    const int late = crossings(hit, 2 * span, 3 * span);
    CHECK(late >= 4);
    CHECK(late <= 6);
    // The first cycle is far shorter than a settled one: it started high.
    size_t first = 0;
    for (size_t i = 1; i < hit.size(); ++i) {
        if (hit[i - 1] < 0.0f && hit[i] >= 0.0f) { first = i; break; }
    }
    REQUIRE(first > 0);
    CHECK(first < kRate / 50 / 2);                  // under half a 50 Hz period
}

TEST_CASE("DrumSynth: tuning moves the tone", "[audio][drumsynth]") {
    DrumSynthParams p = DrumSynthParams::fromPreset(DrumPreset::Tom);
    p.noiseLevel = 0;
    p.pitchSemis = 0;
    const auto low  = renderHit(p, 0.0f);
    const auto high = renderHit(p, 12.0f);
    const int a = crossings(low, 0, kRate / 5);
    const int b = crossings(high, 0, kRate / 5);
    CHECK(std::abs(b - 2 * a) <= 2);                // an octave up: twice the cycles
}

TEST_CASE("DrumSynth: a clap is struck several times before its tail", "[audio][drumsynth]") {
    DrumSynthParams p = DrumSynthParams::fromPreset(DrumPreset::Clap);
    const auto hit = renderHit(p);
    const size_t gap = p.clapGapMs * kRate / 1000;
    // Each strike starts loud again after the one before has died down.
    for (uint8_t s = 1; s < p.claps; ++s) {
        const float before = peakOf(hit, s * gap - gap / 6, s * gap);
        const float after  = peakOf(hit, s * gap, s * gap + gap / 6);
        INFO("strike " << int(s));
        CHECK(after > 2.0f * before);
    }
}

TEST_CASE("DrumSynth: every wave and filter stays stable at the extremes", "[audio][drumsynth]") {
    for (uint8_t w = 0; w < static_cast<uint8_t>(DrumWave::Count); ++w) {
        for (uint8_t f = 0; f < static_cast<uint8_t>(DrumFilter::Count); ++f) {
            for (uint16_t cutoff : {20, 1000, 20000}) {
                DrumSynthParams p;
                p.wave = static_cast<DrumWave>(w);
                p.filter = static_cast<DrumFilter>(f);
                p.cutoffHz = cutoff;
                p.resonance = 100;
                p.toneHz = 2000;
                p.pitchSemis = 48;
                p.noiseLevel = 100;
                p.noiseDecay = 300;
                p.drive = 100;
                const auto hit = renderHit(p, 24.0f);
                for (float s : hit) REQUIRE(std::isfinite(s));
                CHECK(peakOf(hit) < 4.0f);
            }
        }
    }
}

TEST_CASE("DrumSynth: clamp() pulls every field into range", "[audio][drumsynth]") {
    DrumSynthParams p;
    p.wave = static_cast<DrumWave>(9);
    p.filter = static_cast<DrumFilter>(9);
    p.toneHz = 0;
    p.toneLevel = 250;
    p.claps = 0;
    p.clapGapMs = 200;
    p.cutoffHz = 60000;
    p.clamp();
    CHECK(p.wave == DrumWave::Sine);
    CHECK(p.toneHz == 20);
    CHECK(p.toneLevel == 100);
    CHECK(p.claps == 1);
    CHECK(p.clapGapMs == 50);
    CHECK(p.cutoffHz == 20000);
}

// ── kit.json ─────────────────────────────────────────────────────────────────

namespace {

crosspad::KitInfo parseKit(const char* json)
{
    JsonDocument doc;
    REQUIRE(deserializeJson(doc, json) == DeserializationError::Ok);
    crosspad::KitInfo kit;
    REQUIRE(crosspad::kit_parse_metadata(kit, doc));
    REQUIRE(crosspad::kit_parse_pads(kit, doc));
    return kit;
}

} // namespace

TEST_CASE("DrumSynth: kit.json names a pad's source and its sound", "[drumsynth][kit]") {
    const auto kit = parseKit(R"({
      "name": "SYN", "pads": [
        { "source": "synth", "synth": { "preset": "snare" } },
        { "source": "synth", "synth": { "preset": "kick", "tone_hz": 42, "wave": "triangle" } },
        { "samples": ["a.wav"], "synth": { "preset": "clap" } },
        { "samples": ["b.wav"] }
      ]})");
    CHECK(kit.pads[0].synth);
    CHECK(kit.pads[0].drum == DrumSynthParams::fromPreset(DrumPreset::Snare));
    CHECK(kit.pads[1].synth);
    CHECK(kit.pads[1].drum.preset == DrumPreset::Custom);   // edited away from the kick
    CHECK(kit.pads[1].drum.toneHz == 42);
    CHECK(kit.pads[1].drum.wave == DrumWave::Triangle);
    CHECK_FALSE(kit.pads[2].synth);                          // the sound is kept, the samples play
    CHECK(kit.pads[2].drum.preset == DrumPreset::Clap);
    CHECK_FALSE(kit.pads[3].synth);
    CHECK(kit.pads[3].drum == DrumSynthParams());

    // And back: what is written reads as what was read.
    JsonDocument doc;
    REQUIRE(crosspad::kit_serialize(kit, doc));
    std::string text;
    serializeJson(doc, text);
    const auto again = parseKit(text.c_str());
    for (int i = 0; i < 4; ++i) {
        INFO("pad " << i);
        CHECK(again.pads[i].synth == kit.pads[i].synth);
        CHECK(again.pads[i].drum == kit.pads[i].drum);
    }
    CHECK(doc["pads"][3]["synth"].isNull());                 // a default sound is not written
    CHECK(doc["pads"][3]["source"].isNull());
}

TEST_CASE("DrumSynth: a take copies a synth pad's sound and none of its files", "[drumsynth][kit]") {
    const auto kit = parseKit(R"({
      "name": "SYN", "pads": [
        { "source": "synth", "samples": ["a.wav"], "synth": { "preset": "tom" } },
        { "samples": ["b.wav"] }
      ]})");
    auto spec = std::make_unique<crosspad::TakeSpec>();
    REQUIRE(crosspad::buildTakeSpec(kit, 0, *spec));
    CHECK(spec->pads[0].synth);
    CHECK(spec->pads[0].drum.preset == DrumPreset::Tom);
    CHECK(spec->pads[0].layerCount == 0);
    CHECK(spec->pads[1].layerCount == 1);
}

// ── In the sampler engine ────────────────────────────────────────────────────

namespace {

void* heapAlloc(size_t n, void*) { return std::malloc(n); }
void  heapFree(void* p, void*)   { std::free(p); }

/// No files at all: a synth pad must never ask for one.
class NoFiles : public crosspad::ISampleSource {
public:
    bool describe(const char*, crosspad::SampleDesc&) override { ++asked; return false; }
    uint32_t read(const char*, uint32_t, uint32_t, int16_t*) override { ++asked; return 0; }
    uint32_t asked = 0;
};

struct SynthRig {
    NoFiles                 src;
    crosspad::BlockPool     pool;
    crosspad::SampleStore   store;
    crosspad::SamplerEngine engine;
    crosspad::SamplerKit    kit;

    SynthRig()
    {
        crosspad::BlockPool::Config pc;
        pc.blockBytes = 2048;
        pc.pageBytes = 2048 * 8;
        pc.maxPages = 4;
        pc.alloc = &heapAlloc;
        pc.free = &heapFree;
        REQUIRE(pool.configure(pc));
        store.bind(&src, &heapAlloc, &heapFree, nullptr);
        engine.bind(&pool, &store);
        engine.onPrepare(64, kRate);
    }

    void synthPad(uint8_t pad, DrumPreset preset, crosspad::PadMode mode = crosspad::PadMode::OneShot)
    {
        crosspad::KitPad& kp = kit.pad[pad];
        kp = crosspad::KitPad{};
        kp.synth = true;
        kp.drum = DrumSynthParams::fromPreset(preset);
        kp.mode = mode;
        engine.setKit(&kit);
    }

    float run(uint32_t blocks)
    {
        std::vector<float> out(64 * 2);
        float peak = 0.0f;
        for (uint32_t b = 0; b < blocks; ++b) {
            std::fill(out.begin(), out.end(), 0.0f);
            engine.mix(out.data(), 64);
            for (float s : out) {
                REQUIRE(std::isfinite(s));
                peak = std::max(peak, std::fabs(s));
            }
            engine.serviceIo();
        }
        return peak;
    }
};

} // namespace

TEST_CASE("SamplerEngine plays a synth pad with no sample, and lets it end", "[samplerengine][drumsynth]") {
    SynthRig rig;
    rig.synthPad(0, DrumPreset::ClosedHat);
    REQUIRE(rig.kit.pad[0].playable());

    rig.engine.noteOn(0, 127);
    CHECK(rig.run(1) > 0.0f);                       // heard in the block it was hit in
    CHECK(rig.engine.padSounding(0));
    CHECK(rig.engine.streamingVoices() == 0);

    rig.run(200);                                   // ~290 ms: a closed hat is long gone
    CHECK_FALSE(rig.engine.padSounding(0));
    CHECK(rig.engine.voicesActive() == 0);
    CHECK(rig.src.asked == 0);                      // the card was never asked
    CHECK(rig.engine.counters().notesStarted == 1);
}

TEST_CASE("SamplerEngine: velocity scales a synth hit, the pad retriggers itself", "[samplerengine][drumsynth]") {
    SynthRig rig;
    rig.synthPad(0, DrumPreset::Kick);
    rig.engine.noteOn(0, 127);
    const float loud = rig.run(4);
    rig.engine.allNotesOff();
    rig.run(10);

    rig.engine.noteOn(0, 32);
    const float soft = rig.run(4);
    CHECK(soft < loud * 0.5f);

    rig.engine.noteOn(0, 100);                      // the pad cuts its own sound
    rig.run(10);
    CHECK(rig.engine.voicesActive() == 1);
}

TEST_CASE("SamplerEngine: a Hold synth pad stops on release, a one-shot does not", "[samplerengine][drumsynth]") {
    SynthRig rig;
    rig.synthPad(0, DrumPreset::OpenHat, crosspad::PadMode::Hold);
    rig.synthPad(1, DrumPreset::OpenHat);

    rig.engine.noteOn(0, 127);
    rig.engine.noteOn(1, 127);
    rig.run(4);
    rig.engine.noteOff(0);
    rig.engine.noteOff(1);
    rig.run(20);                                    // ~30 ms: past the 8 ms release
    CHECK_FALSE(rig.engine.padSounding(0));
    CHECK(rig.engine.padSounding(1));               // an open hat rings ~420 ms
}

TEST_CASE("SamplerEngine: a synth pad is not armed; its hit goes through noteOn", "[samplerengine][drumsynth]") {
    SynthRig rig;
    rig.synthPad(0, DrumPreset::Snare);
    CHECK_FALSE(rig.engine.arm(0, 0));
    CHECK_FALSE(rig.engine.fire(0, 0, 100));
    rig.engine.noteOn(0, 100);
    CHECK(rig.run(1) > 0.0f);
}
