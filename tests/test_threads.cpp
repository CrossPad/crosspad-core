// SPDX-License-Identifier: GPL-3.0-or-later
//
// The render against everything that plays into it, each on a thread of its
// own as on the board's two cores. What goes wrong here goes wrong rarely:
// build with -fsanitize=thread to see it at once.
#include <catch2/catch_test_macros.hpp>

#include "crosspad/event/SyncEventBus.hpp"
#include "crosspad/instrument/PitchedInstrument.hpp"
#include "crosspad/pad/PadLedController.hpp"
#include "crosspad/sampler/SamplerEngine.hpp"
#include "crosspad/sequencer/MetronomeNode.hpp"
#include "crosspad/sequencer/PatternSequencer.hpp"
#include "crosspad/status/CrosspadStatus.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace crosspad;

namespace {

constexpr uint32_t kFrames = 64;
constexpr uint32_t kRate = 44100;

void shortSleep() { std::this_thread::sleep_for(std::chrono::microseconds(50)); }

/// Every one of @p loops over and over, each on its own thread, for a moment.
void together(std::vector<std::function<void()>> loops)
{
    std::atomic<bool> go{true};
    std::vector<std::thread> threads;
    for (auto& loop : loops) threads.emplace_back([&go, &loop] { while (go) loop(); });
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    go = false;
    for (auto& t : threads) t.join();
}

float loudest(const std::vector<float>& out)
{
    float peak = 0.0f;
    for (float v : out) peak = std::isfinite(v) ? std::max(peak, std::fabs(v)) : INFINITY;
    return peak;
}

SampleBank* bankOf(int16_t level)
{
    auto* bank = new SampleBank([](size_t n) { return std::malloc(n); }, [](void* p) { std::free(p); });
    constexpr uint32_t kLength = 2000;
    int16_t* pcm = bank->allocPcm(kLength);
    for (uint32_t i = 0; i < kLength; ++i) pcm[i] = level;
    Zone z;
    z.pcm = pcm; z.length = kLength; z.rootMidi = 60.0f;
    z.loopStart = 100; z.loopEnd = 1900;
    bank->addZone(z);
    return bank;
}

} // namespace

TEST_CASE("Threads: notes, a cap, a view and new banks under the pitched render", "[threads][instrument]")
{
    PitchedInstrument inst;
    inst.onPrepare(kFrames, kRate);
    InstrumentParams p;
    p.maxVoices = PitchedInstrument::kMaxSounding;
    p.releaseMs = 5.0f;
    inst.setParams(p);
    inst.setBank(bankOf(1000));

    std::vector<float> out(kFrames * 2);
    float peak = 0.0f;
    const auto render = [&] {
        std::fill(out.begin(), out.end(), 0.0f);
        inst.mix(out.data(), kFrames);
        peak = std::max(peak, loudest(out));
    };
    // More at once than there are places: steals, and fades cut for their slot.
    int turn = 0;
    const auto play = [&] {
        ++turn;
        for (int i = 0; i < 40; ++i) inst.noteOn(static_cast<uint8_t>(30 + (turn * 7 + i) % 60), 100, i % 16);
        for (int i = 0; i < 60; ++i) inst.noteOff(static_cast<uint8_t>(30 + i));
        if (turn % 16 == 0) inst.allNotesOff();
        shortSleep();
    };
    const auto swap = [&] {
        bool safe = false;
        SampleBank* old = inst.installBank(bankOf(1000), p, nullptr, 1000, shortSleep, &safe);
        if (safe) delete old;
        inst.editZone(0, 60.0f, 200, 1800, 1000, shortSleep);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    };
    const auto look = [&] {
        inst.setParams(p);
        if (inst.soundingVoices() > PitchedInstrument::kMaxVoices) std::abort();
        shortSleep();
    };
    together({render, play, swap, look});

    // Every note was let go of: each comes to its end.
    for (int i = 0; i < 60; ++i) inst.noteOff(static_cast<uint8_t>(30 + i));
    for (int i = 0; i < 50; ++i) render();
    CHECK(inst.activeVoices() == 0);
    // 32 voices of 1000/32768 at 100/127, however they were stolen.
    CHECK(peak < 32 * 0.031f);
    CHECK(peak > 0.0f);
    delete inst.installBank(nullptr, p, nullptr, 1, nullptr, nullptr);
}

TEST_CASE("Threads: a release and a steal in the middle of a block wait for the next one", "[threads][instrument]")
{
    PitchedInstrument inst;
    inst.onPrepare(kFrames, kRate);
    InstrumentParams p;
    p.attackMs = 0.0f;
    p.releaseMs = 0.0f;
    inst.setParams(p);
    inst.setBank(bankOf(1000));
    inst.noteOn(60, 127, 0);
    std::vector<float> out(kFrames * 2, 0.0f);
    inst.noteOff(60);
    CHECK(inst.soundingVoices() == 1);   // until the render has ended it
    inst.mix(out.data(), kFrames);
    CHECK(inst.activeVoices() == 0);
    delete inst.installBank(nullptr, p, nullptr, 1, nullptr, nullptr);
}

namespace {

class Tone : public ISampleSource {
public:
    bool describe(const char*, SampleDesc& d) override
    {
        d.frames = 400; d.sampleRate = kRate; d.channels = 1; d.bits = 16;
        return true;
    }
    uint32_t read(const char*, uint32_t first, uint32_t n, int16_t* dst) override
    {
        if (first >= 400) return 0;
        n = std::min(n, 400 - first);
        std::fill(dst, dst + n, int16_t{1000});
        return n;
    }
};

struct SamplerRig {
    Tone source;
    BlockPool pool;
    SampleStore store;
    SamplerEngine engine;
    SamplerKit kit;
    KitPad first, second;   ///< two kits' pad 0: different in every field

    SamplerRig()
    {
        const auto alloc = [](size_t n, void*) { return std::malloc(n); };
        const auto free = [](void* p, void*) { std::free(p); };
        BlockPool::Config c;
        c.blockBytes = 2048; c.pageBytes = 2048 * 8; c.maxPages = 4;
        c.alloc = alloc; c.free = free;
        REQUIRE(pool.configure(c));
        store.bind(&source, alloc, free, nullptr);
        engine.bind(&pool, &store);
        engine.onPrepare(kFrames, kRate);
        engine.setParams({});
        for (uint8_t i = 0; i < 4; ++i) {
            first.layers[i].slot = store.load(("a" + std::to_string(i)).c_str(), 1024);
            first.layers[i].end = 400;
        }
        first.layerCount = 4;
        first.gain = 0.5f;
        second.layers[0].slot = store.load("b", 1024);
        second.layers[0].end = 100;
        second.layerCount = 1;
        second.gain = 0.25f;
        second.mode = PadMode::Hold;
        kit.pad[0] = first;
        engine.setKit(&kit);
    }
};

} // namespace

TEST_CASE("Threads: a note in the middle of a pad's swap reads one whole pad", "[threads][samplerengine]")
{
    SamplerRig rig;
    const KitPad& read = rig.kit.pad[0];   // as noteOn() holds it
    rig.engine.replacePad(rig.kit, 0, rig.second, nullptr);
    CHECK(read.layerCount == 4);
    CHECK(read.gain == 0.5f);
    CHECK(read.layers[0].slot == rig.first.layers[0].slot);
    CHECK(rig.kit.pad[0].layerCount == 1);
    CHECK(rig.kit.pad[0].gain == 0.25f);
    int named = 0;
    for (const KitPad& kp : rig.kit.pad) named += kp.layerCount;
    CHECK(named == 1);                     // the spare is no pad
    const SamplerKit copy = rig.kit;
    CHECK(copy.pad[0].layerCount == 1);
}

TEST_CASE("Threads: pads swapped under played ones", "[threads][samplerengine]")
{
    SamplerRig rig;
    std::vector<float> out(kFrames * 2);
    float peak = 0.0f;
    bool turn = false;
    together({
        [&] {
            std::fill(out.begin(), out.end(), 0.0f);
            rig.engine.mix(out.data(), kFrames);
            rig.engine.serviceIo();
            peak = std::max(peak, loudest(out));
        },
        [&] {
            for (uint8_t v = 1; v < 127; v += 20) rig.engine.noteOn(0, v);
            rig.engine.noteOff(0);
            shortSleep();
        },
        [&] {
            turn = !turn;
            rig.engine.replacePad(rig.kit, 0, turn ? rig.second : rig.first, shortSleep);
            shortSleep();
        },
    });
    CHECK(peak > 0.0f);
    CHECK(std::isfinite(peak));
}

TEST_CASE("Threads: pads pressed, sounding and dimmed while the LEDs are painted", "[threads][led]")
{
    struct Strip : ILedStrip {
        std::mutex m;
        void begin() override {}
        void setPixel(uint16_t, RgbColor) override {}
        void refresh() override {}
        uint16_t getPixelCount() const override { return 16; }
        void lock() override { m.lock(); }
        void unlock() override { m.unlock(); }
    } strip;
    SyncEventBus bus;
    PadLedController leds;
    leds.init(strip, bus, nullptr);
    leds.setCoalescedRefresh(true);
    leds.begin();
    together({
        [&] { for (uint8_t p = 0; p < 16; ++p) { leds.notifyNoteOn(p, 100); leds.notifyAftertouch(p, 60); leds.notifyNoteOff(p); } },
        [&] { for (uint8_t p = 0; p < 16; ++p) { leds.notifyNotePlay(p, true); leds.notifyNoteDimmed(p, p & 1); leds.notifyNotePlay(p, false); } },
        [&] { leds.update(); },
        [&] { leds.setAnimating(true); leds.setAnimating(false); },
    });
}

TEST_CASE("Threads: the transport's state is read while it changes", "[threads][sequencer]")
{
    MetronomeNode clock;
    clock.onPrepare(kFrames, kRate);
    PatternSequencer seq;
    seq.attach(&clock);
    std::vector<float> out(kFrames * 2);
    together({
        [&] { seq.playback(); seq.overdub(); seq.stop(); },
        [&] { if (seq.state() != SequencerState::Idle) seq.poll(); (void)seq.isRecording(); (void)seq.mode(); },
        [&] { clock.mix(out.data(), kFrames); },
    });
    seq.stop();
    CHECK(seq.state() == SequencerState::Idle);
}

TEST_CASE("Threads: the battery is shown while it is read", "[threads][status]")
{
    CrosspadStatus status;
    together({
        [&] { status.batteryPct = 57; status.batteryLow = false; status.stm32.chargingStatus = true; },
        [&] { status.stm32.SetStm32Status(0x08, 0); },
        [&] { if (status.batteryPct > 100 || (status.batteryLow && status.stm32.chargingStatus)) std::abort(); },
    });
}
