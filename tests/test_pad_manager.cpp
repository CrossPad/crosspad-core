// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>
#include "test_helpers.hpp"
#include "crosspad/pad/IPadLogicHandler.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <thread>

using namespace crosspad;

namespace {

// Dummy pad logic handler — just tracks activation for push/pop tests.
class DummyPadLogic : public IPadLogicHandler {
public:
    void onActivate(PadManager&) override { activateCount++; }
    void onDeactivate(PadManager&) override { deactivateCount++; }
    void onPadPress(PadManager&, uint8_t, uint8_t) override {}
    void onPadRelease(PadManager&, uint8_t) override {}
    void onPadPressure(PadManager&, uint8_t, uint8_t) override {}

    int activateCount = 0;
    int deactivateCount = 0;
};

} // namespace

TEST_CASE("PadManager: init via platform init", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());
}

TEST_CASE("PadManager: pad press and release", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());

    auto& pm = platform.padManager;

    SECTION("pad starts unpressed") {
        REQUIRE_FALSE(pm.isPadPressed(0));
    }

    SECTION("press sets state, release clears it") {
        pm.handlePadPress(0, 127);
        REQUIRE(pm.isPadPressed(0));

        pm.handlePadRelease(0);
        REQUIRE_FALSE(pm.isPadPressed(0));
    }

    SECTION("multiple pads are independent") {
        pm.handlePadPress(0, 100);
        pm.handlePadPress(3, 80);

        REQUIRE(pm.isPadPressed(0));
        REQUIRE(pm.isPadPressed(3));
        REQUIRE_FALSE(pm.isPadPressed(1));

        pm.handlePadRelease(0);
        REQUIRE_FALSE(pm.isPadPressed(0));
        REQUIRE(pm.isPadPressed(3));
    }
}

TEST_CASE("PadManager: note mapping", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());

    auto& pm = platform.padManager;

    SECTION("set and get pad note") {
        pm.setPadNote(0, 60);
        REQUIRE(pm.getPadNote(0) == 60);

        pm.setPadNote(15, 72);
        REQUIRE(pm.getPadNote(15) == 72);
    }

    SECTION("set and get pad channel") {
        pm.setPadChannel(0, 5);
        REQUIRE(pm.getPadChannel(0) == 5);
    }
}

TEST_CASE("PadManager: input suppression", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());

    auto& pm = platform.padManager;

    pm.setInputSuppressed(true);
    REQUIRE(pm.isInputSuppressed());

    pm.setInputSuppressed(false);
    REQUIRE_FALSE(pm.isInputSuppressed());
}

TEST_CASE("PadManager: LED color management", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());

    auto& pm = platform.padManager;

    SECTION("set and get default color") {
        pm.setDefaultColor(255, 0, 128);
        auto color = pm.getPadColor(0);
        REQUIRE(color.R == 255);
        REQUIRE(color.G == 0);
        REQUIRE(color.B == 128);
    }
}

TEST_CASE("PadManager: brightness", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());

    auto& pm = platform.padManager;

    pm.setBrightness(200);
    REQUIRE(pm.getBrightness() == 200);

    pm.setBrightness(0);
    REQUIRE(pm.getBrightness() == 0);

    pm.setBrightness(255);
    REQUIRE(pm.getBrightness() == 255);
}

TEST_CASE("PadManager: MIDI output on pad press", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());

    test::RecordingMidiOutput midiOut;
    auto& services = getPlatformServices();
    services.setMidiOutput(&midiOut);

    auto* settings = CrosspadSettings::getInstance();
    settings->keypad.enableKeypad = true;
    settings->keypad.sendCC = false;

    auto& pm = platform.padManager;
    pm.handlePadPress(0, 100);
    pm.handlePadRelease(0);

    REQUIRE(midiOut.count() >= 2); // at least NoteOn + NoteOff

    // Cleanup
    settings->keypad.enableKeypad = true;
    services.setMidiOutput(nullptr);
}

TEST_CASE("PadManager: Send CC turns pad notes into Control Changes", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());

    test::RecordingMidiOutput midiOut;
    auto& services = getPlatformServices();
    services.setMidiOutput(&midiOut);

    auto* settings = CrosspadSettings::getInstance();
    settings->keypad.enableKeypad = true;
    settings->keypad.sendCC = true;

    auto& pm = platform.padManager;
    const uint8_t note = pm.getMidiNoteForPad(3);
    const uint8_t channel = pm.getPadChannel(3);
    pm.handlePadPress(3, 90);
    pm.handlePadRelease(3);

    using Msg = test::RecordingMidiOutput::Msg;
    REQUIRE(midiOut.count() == 2);
    CHECK(midiOut.msgs[0].type == Msg::CC);
    CHECK(midiOut.msgs[0].controller == note);
    CHECK(midiOut.msgs[0].value == 90);
    CHECK(midiOut.msgs[0].channel == channel);
    CHECK(midiOut.msgs[1].type == Msg::CC);
    CHECK(midiOut.msgs[1].controller == note);
    CHECK(midiOut.msgs[1].value == 0);
    CHECK(midiOut.msgs[1].channel == channel);

    // A zero-velocity press still reads as a press, not as a release.
    midiOut.clear();
    pm.handlePadPress(3, 0);
    REQUIRE(midiOut.count() == 1);
    CHECK(midiOut.msgs[0].value == 1);
    pm.handlePadRelease(3);

    // Off again: back to notes.
    settings->keypad.sendCC = false;
    midiOut.clear();
    pm.handlePadPress(3, 90);
    pm.handlePadRelease(3);
    REQUIRE(midiOut.count() == 2);
    CHECK(midiOut.msgs[0].type == Msg::NoteOn);
    CHECK(midiOut.msgs[1].type == Msg::NoteOff);

    services.setMidiOutput(nullptr);
}

TEST_CASE("PadManager: pushPadLogic/popPadLogic stack", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());

    auto& pm = platform.padManager;

    auto a = std::make_shared<DummyPadLogic>();
    auto b = std::make_shared<DummyPadLogic>();
    pm.registerPadLogic("A", a);
    pm.registerPadLogic("B", b);

    pm.setActivePadLogic("A");
    REQUIRE(pm.getActivePadLogic() == "A");
    REQUIRE(a->activateCount == 1);

    pm.pushPadLogic("B");
    REQUIRE(pm.getActivePadLogic() == "B");
    REQUIRE(a->deactivateCount == 1); // pushing away from A deactivates it
    REQUIRE(b->activateCount == 1);

    pm.popPadLogic();
    REQUIRE(pm.getActivePadLogic() == "A");
    REQUIRE(b->deactivateCount == 1); // popping away from B deactivates it
    REQUIRE(a->activateCount == 2);   // restored A is re-activated

    // popPadLogic() on an empty stack is a no-op — no crash, state unchanged.
    pm.popPadLogic();
    REQUIRE(pm.getActivePadLogic() == "A");
    REQUIRE(a->activateCount == 2);
    REQUIRE(b->deactivateCount == 1);
}

namespace {

// Records which source each press and release reached the handler with.
class SourceSpy : public IPadLogicHandler {
public:
    void onActivate(PadManager&) override {}
    void onDeactivate(PadManager&) override {}
    void onPadPress(PadManager& pm, uint8_t pad, uint8_t) override { pressSeen = pm.pressSource(pad); }
    void onPadRelease(PadManager& pm, uint8_t pad) override { releaseSeen = pm.pressSource(pad); }
    void onPadPressure(PadManager&, uint8_t, uint8_t) override {}

    EventSource pressSeen   = EventSource::System;
    EventSource releaseSeen = EventSource::System;
};

} // namespace

TEST_CASE("PadManager: a handler can tell a played-back hit from a finger", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());
    auto& pm = platform.padManager;
    auto spy = std::make_shared<SourceSpy>();
    pm.registerPadLogic("Spy", spy);
    pm.setActivePadLogic("Spy");

    pm.handlePadPress(2, 100, EventSource::SequencerCallback);
    REQUIRE(spy->pressSeen == EventSource::SequencerCallback);
    pm.handlePadRelease(2, EventSource::SequencerCallback);
    REQUIRE(spy->releaseSeen == EventSource::SequencerCallback);

    pm.handlePadPress(2, 100);
    REQUIRE(spy->pressSeen == EventSource::PadManager);
    pm.handlePadRelease(2);
    REQUIRE(spy->releaseSeen == EventSource::PadManager);
}

TEST_CASE("PadManager: the press source is per pad", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());
    auto& pm = platform.padManager;
    pm.handlePadPress(1, 100, EventSource::SequencerCallback);
    pm.handlePadPress(5, 100);
    REQUIRE(pm.pressSource(1) == EventSource::SequencerCallback);
    REQUIRE(pm.pressSource(5) == EventSource::PadManager);
}

TEST_CASE("PadManager: getPadLogic finds a registered handler by name", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());
    auto& pm = platform.padManager;
    auto spy = std::make_shared<SourceSpy>();
    pm.registerPadLogic("Spy", spy);
    REQUIRE(pm.getPadLogic("Spy") == spy);
    REQUIRE(pm.getPadLogic("Nobody") == nullptr);
}

TEST_CASE("PadManager: the input tap sees played pads, not the sequencer's", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());
    auto& pm = platform.padManager;

    struct Seen { int count = 0; uint8_t pad = 0, vel = 0; } seen;
    pm.setInputTap([](void* ctx, uint8_t pad, uint8_t vel) {
        auto* s = static_cast<Seen*>(ctx);
        ++s->count;
        s->pad = pad;
        s->vel = vel;
    }, &seen);

    SECTION("a played press, also with app pad logic active") {
        pm.registerPadLogic("Dummy", std::make_shared<DummyPadLogic>());
        pm.setActivePadLogic("Dummy");
        pm.handlePadPress(5, 90);
        REQUIRE(seen.count == 1);
        CHECK(seen.pad == 5);
        CHECK(seen.vel == 90);
    }

    SECTION("the sequencer's playback is not tapped") {
        pm.handlePadPress(2, 100, EventSource::SequencerCallback);
        CHECK(seen.count == 0);
    }

    SECTION("an app's own playback (a kit's preview) is not tapped") {
        pm.handlePadPress(4, 100, EventSource::App);
        CHECK(seen.count == 0);
    }

    SECTION("a suppressed press is not tapped") {
        pm.setInputSuppressed(true);
        pm.handlePadPress(1, 100);
        CHECK(seen.count == 0);
    }
}

TEST_CASE("PadManager: the last player press is stamped, whatever logic is active", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());
    auto& pm = platform.padManager;
    CHECK(pm.lastPlayerPress() == 0);

    pm.registerPadLogic("Dummy", std::make_shared<DummyPadLogic>());
    pm.setActivePadLogic("Dummy");
    pm.handlePadPress(5, 90);
    const uint32_t first = pm.lastPlayerPress();
    CHECK((first & 0xF) == 5);

    SECTION("the same pad again is a new stamp") {
        pm.handlePadPress(5, 90);
        CHECK(pm.lastPlayerPress() != first);
        CHECK((pm.lastPlayerPress() & 0xF) == 5);
    }

    SECTION("the sequencer's playback and an app's own leave it") {
        pm.handlePadPress(2, 100, EventSource::SequencerCallback);
        pm.handlePadPress(3, 100, EventSource::App);
        CHECK(pm.lastPlayerPress() == first);
    }
}

namespace {

// Counts the presses and releases that reach it; buttons-only on request.
class CountingLogic : public DummyPadLogic {
public:
    explicit CountingLogic(bool buttons = false) : buttons_(buttons) {}
    bool buttonsOnly() const override { return buttons_; }
    void onPadPress(PadManager&, uint8_t pad, uint8_t) override { ++presses; lastPad = pad; }
    void onPadRelease(PadManager&, uint8_t) override { ++releases; }
    int presses = 0, releases = 0;
    uint8_t lastPad = 0xFF;
private:
    bool buttons_;
};

} // namespace

TEST_CASE("PadManager: a buttons-only logic takes a finger; every other note plays under it",
          "[pad][buttons]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());
    auto& pm = platform.padManager;
    auto inst = std::make_shared<CountingLogic>();
    auto map  = std::make_shared<CountingLogic>(true);
    pm.registerPadLogic("Inst", inst);
    pm.registerPadLogic("Map", map);
    pm.setBasePadLogic("Inst");
    pm.pushPadLogic("Map");
    REQUIRE(pm.getActivePadLogic() == "Map");

    SECTION("a finger chooses on the map and plays nothing") {
        pm.handlePadPress(3, 100);
        pm.handlePadRelease(3);
        CHECK(map->presses == 1);
        CHECK(map->releases == 1);
        CHECK(inst->presses == 0);
        CHECK(inst->releases == 0);
    }

    for (const EventSource src : {EventSource::SequencerCallback, EventSource::MidiInput,
                                  EventSource::App}) {
        DYNAMIC_SECTION("a note from source " << static_cast<int>(src) << " sounds under the map") {
            pm.handlePadPress(7, 90, src);
            pm.handlePadRelease(7, src);
            CHECK(inst->presses == 1);
            CHECK(inst->lastPad == 7);
            CHECK(inst->releases == 1);
            CHECK(map->presses == 0);
            CHECK(map->releases == 0);
        }
    }

    SECTION("the logic under is the one the map was pushed over, not the base") {
        auto app = std::make_shared<CountingLogic>();
        pm.registerPadLogic("App", app);
        pm.popPadLogic();
        pm.pushPadLogic("App");
        pm.pushPadLogic("Map");
        pm.handlePadPress(1, 100, EventSource::SequencerCallback);
        CHECK(app->presses == 1);
        CHECK(inst->presses == 0);
    }

    SECTION("with the map gone the notes go back to the active logic") {
        pm.popPadLogic();
        pm.handlePadPress(2, 100, EventSource::MidiInput);
        pm.handlePadPress(2, 100);
        CHECK(inst->presses == 2);
        CHECK(map->presses == 0);
    }
}

TEST_CASE("PadManager: a finger on a buttons-only logic is not the recorder's input",
          "[pad][buttons]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());
    auto& pm = platform.padManager;
    int tapped = 0;
    pm.setInputTap([](void* ctx, uint8_t, uint8_t) { ++*static_cast<int*>(ctx); }, &tapped);
    pm.registerPadLogic("Inst", std::make_shared<CountingLogic>());
    pm.registerPadLogic("Map", std::make_shared<CountingLogic>(true));
    pm.setBasePadLogic("Inst");
    pm.pushPadLogic("Map");

    pm.handlePadPress(4, 100);                          // a button press
    CHECK(tapped == 0);
    pm.handlePadPress(4, 100, EventSource::MidiInput);  // a host's note, recorded as ever
    CHECK(tapped == 1);
    pm.popPadLogic();
    pm.handlePadPress(4, 100);                          // a finger playing the instrument
    CHECK(tapped == 2);
}

namespace {

// 16 levels of pitch on pad 6, for whatever is struck; reads back what the
// recorder said a played-back press was.
class LevelsLogic : public IPadLogicHandler {
public:
    void onActivate(PadManager&) override {}
    void onDeactivate(PadManager&) override {}
    void onPadPress(PadManager& pm, uint8_t pad, uint8_t) override { seen = pm.pressPerformance(pad); }
    void onPadRelease(PadManager&, uint8_t) override {}
    void onPadPressure(PadManager&, uint8_t, uint8_t) override {}
    PadPerformance performance(uint8_t, uint8_t& velocity) const override {
        velocity = 127;
        PadPerformance p;
        p.levels = PadLevels::Pitch;
        p.source = 6;
        return p;
    }
    PadPerformance seen;
};

} // namespace

TEST_CASE("PadManager: what a press would sound as comes from the active logic", "[pad][levels]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());
    auto& pm = platform.padManager;

    uint8_t vel = 30;
    REQUIRE(pm.performanceFor(3, vel).plain());     // the default logic has no mode
    REQUIRE(vel == 30);

    auto lv = std::make_shared<LevelsLogic>();
    pm.registerPadLogic("Levels", lv);
    pm.setActivePadLogic("Levels");
    const PadPerformance p = pm.performanceFor(3, vel);
    REQUIRE(p.levels == PadLevels::Pitch);
    REQUIRE(p.source == 6);
    REQUIRE(vel == 127);

    /* A played-back press carries what was recorded; a finger's is plain. */
    PadPerformance rec;
    rec.levels = PadLevels::Velocity;
    rec.source = 2;
    pm.handlePadPress(9, 55, EventSource::SequencerCallback, rec);
    REQUIRE(lv->seen.levels == PadLevels::Velocity);
    REQUIRE(lv->seen.source == 2);
    pm.handlePadPress(9, 55);
    REQUIRE(lv->seen.plain());
}

namespace {
/// Counts the strip lock: the audio render must never take it.
struct LockCountingStrip : test::MockLedStrip {
    void lock() override { ++locks; }
    int locks = 0;
};
} // namespace

TEST_CASE("PadManager: pad pan is the wire value minus its centre", "[pad][pan]") {
    STATIC_REQUIRE(IPadLogicHandler::panFromWire(0) == IPadLogicHandler::kPanMin);
    STATIC_REQUIRE(IPadLogicHandler::panFromWire(IPadLogicHandler::kPanWireCentre)
                   == IPadLogicHandler::kPanCentre);
    STATIC_REQUIRE(IPadLogicHandler::panFromWire(127) == IPadLogicHandler::kPanMax);

    struct PanLogic : DummyPadLogic {
        void onPadPan(PadManager&, uint8_t pad, int8_t pan) override { lastPad = pad; lastPan = pan; }
        uint8_t lastPad = 0xFF;
        int8_t lastPan = 1;
    };
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());
    auto& pm = platform.padManager;
    auto logic = std::make_shared<PanLogic>();
    pm.registerPadLogic("pan", logic);
    pm.setActivePadLogic("pan");

    pm.notifyPadPan(5, IPadLogicHandler::panFromWire(0));
    REQUIRE(logic->lastPad == 5);
    REQUIRE(logic->lastPan == IPadLogicHandler::kPanMin);
    REQUIRE(pm.getPadPan(5) == IPadLogicHandler::kPanMin);
}

TEST_CASE("PadManager: deactivation waits for a press in flight on another thread", "[pad][dispatch]") {
    struct HeldPressLogic : DummyPadLogic {
        std::promise<void> entered, release, deactivated;
        std::atomic<int> inFlight{0};
        std::atomic<int> inFlightAtDeactivate{-1};
        void onPadPress(PadManager&, uint8_t, uint8_t) override {
            ++inFlight;
            entered.set_value();
            release.get_future().wait();
            --inFlight;
        }
        void onDeactivate(PadManager&) override {
            inFlightAtDeactivate = inFlight.load();
            deactivated.set_value();
        }
    };
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());
    auto& pm = platform.padManager;
    auto logic = std::make_shared<HeldPressLogic>();
    pm.registerPadLogic("held", logic);
    pm.setActivePadLogic("held");

    auto deactivated = logic->deactivated.get_future();
    std::thread press([&] { pm.handlePadPress(0, 100); });
    logic->entered.get_future().wait();

    std::thread teardown([&] { pm.setActivePadLogic(""); });
    // The press is held: the teardown must not reach onDeactivate.
    REQUIRE(deactivated.wait_for(std::chrono::milliseconds(200)) == std::future_status::timeout);

    logic->release.set_value();
    press.join();
    teardown.join();
    REQUIRE(deactivated.wait_for(std::chrono::seconds(0)) == std::future_status::ready);
    REQUIRE(logic->inFlightAtDeactivate == 0);
}

TEST_CASE("PadManager: deactivation waits for a touch in flight on another thread", "[pad][dispatch]") {
    struct HeldTouchLogic : DummyPadLogic {
        std::promise<void> entered, release, deactivated;
        std::atomic<int> inFlight{0};
        std::atomic<int> inFlightAtDeactivate{-1};
        void onPadTouch(PadManager&, uint8_t, bool) override {
            ++inFlight;
            entered.set_value();
            release.get_future().wait();
            --inFlight;
        }
        void onDeactivate(PadManager&) override {
            inFlightAtDeactivate = inFlight.load();
            deactivated.set_value();
        }
    };
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());
    auto& pm = platform.padManager;
    auto logic = std::make_shared<HeldTouchLogic>();
    pm.registerPadLogic("touch", logic);
    pm.setActivePadLogic("touch");

    auto deactivated = logic->deactivated.get_future();
    std::thread touch([&] { pm.handlePadTouch(3, true); });
    logic->entered.get_future().wait();

    std::thread teardown([&] { pm.setActivePadLogic(""); });
    REQUIRE(deactivated.wait_for(std::chrono::milliseconds(200)) == std::future_status::timeout);

    logic->release.set_value();
    touch.join();
    teardown.join();
    REQUIRE(deactivated.wait_for(std::chrono::seconds(0)) == std::future_status::ready);
    REQUIRE(logic->inFlightAtDeactivate == 0);
}

TEST_CASE("PadManager: no pad callback reaches a handler after its onDeactivate", "[pad][dispatch]") {
    struct CheckedLogic : DummyPadLogic {
        std::atomic<bool> deactivated{false};
        std::atomic<int> inFlight{0};
        std::atomic<int> violations{0};
        std::atomic<int> presses{0};
        void onPadPress(PadManager&, uint8_t, uint8_t) override {
            ++inFlight;
            if (deactivated) ++violations;
            ++presses;
            --inFlight;
        }
        void onPadRelease(PadManager&, uint8_t) override {
            ++inFlight;
            if (deactivated) ++violations;
            --inFlight;
        }
        void onDeactivate(PadManager&) override {
            if (inFlight != 0) ++violations;
            deactivated = true;
        }
    };
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());
    auto& pm = platform.padManager;
    auto logic = std::make_shared<CheckedLogic>();
    pm.registerPadLogic("checked", logic);

    constexpr int kToggles = 300;
    std::atomic<bool> done{false};
    std::thread pads([&] {
        for (uint8_t i = 0; !done; i = (uint8_t)((i + 1) % 16)) {
            pm.handlePadPress(i, 100);
            pm.handlePadRelease(i);
        }
    });
    // Only this thread changes the logic, so "deactivated" is cleared before
    // the handler can be dispatched to again.
    for (int t = 0; t < kToggles; ++t) {
        logic->deactivated = false;
        pm.setActivePadLogic("checked");
        while (logic->presses.load() <= t) std::this_thread::yield();
        pm.setActivePadLogic("");
    }
    done = true;
    pads.join();

    REQUIRE(logic->presses.load() >= kToggles);
    REQUIRE(logic->violations == 0);
}

TEST_CASE("PadLedController: coalesced, a voice's start is painted by update(), not by its caller",
          "[pad][led]") {
    LockCountingStrip strip;
    crosspad::SyncEventBus bus;
    crosspad::PadLedController leds;
    leds.init(strip, bus, nullptr);
    leds.begin();

    // Immediate mode: the engine's report sends a frame right away.
    int frames = strip.refreshCount;
    leds.notifyNotePlay(3, true);
    REQUIRE(strip.refreshCount == frames + 1);

    // Coalesced (the board): the report, made from the audio render, only
    // records the state -- no pixels, no strip lock, no frame -- and the next
    // tick paints and sends.
    leds.setCoalescedRefresh(true);
    leds.update();
    frames = strip.refreshCount;
    const int locks = strip.locks;
    leds.notifyNotePlay(3, false);
    leds.notifyNotePlay(4, true);
    REQUIRE(strip.locks == locks);
    REQUIRE(strip.refreshCount == frames);
    leds.update();
    REQUIRE(strip.locks > locks);
    REQUIRE(strip.refreshCount == frames + 1);
    leds.update();                      // nothing new: no frame
    REQUIRE(strip.refreshCount == frames + 1);
}

TEST_CASE("PadLedController: a dimmed Loop pad stays visible whatever its playing colour",
          "[pad][led]") {
    test::MockLedStrip strip;
    crosspad::SyncEventBus bus;
    crosspad::PadLedController leds;
    leds.init(strip, bus, nullptr);
    leds.begin();
    const auto peakOf = [](crosspad::RgbColor c) { return std::max({c.R, c.G, c.B}); };

    // A bright playing colour: half of it would be above the ceiling.
    leds.setPadPlayingColor(0, 0, 200, 255);
    leds.notifyNoteDimmed(0, true);
    REQUIRE(peakOf(strip.pixels[0]) <= crosspad::PadLedController::kDimmedMaxPeak);
    REQUIRE(peakOf(strip.pixels[0]) >= crosspad::PadLedController::kDimmedMaxPeak - 1);
    REQUIRE(strip.pixels[0].R == 0);                       // the hue is kept

    // A dark one (a kit's colour_pressed at 0x31): a quarter of it was 4 % of
    // full scale, next to nothing on a WS2812. It is raised to the floor.
    leds.setPadPlayingColor(1, 0, 0x25, 0x31);
    leds.notifyNoteDimmed(1, true);
    REQUIRE(peakOf(strip.pixels[1]) >= crosspad::PadLedController::kDimmedMinPeak - 1);
    REQUIRE(peakOf(strip.pixels[1]) < 0x31);               // still dimmer than playing
}

TEST_CASE("PadManager: a kit's notes outlive its pads", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());
    auto& pm = platform.padManager;

    auto kit = std::make_unique<Pad[]>(16);
    for (uint8_t i = 0; i < 16; ++i) {
        kit[i].number = i;
        kit[i].note = static_cast<uint8_t>(60 + i);
    }
    pm.loadPadConfig(kit.get(), 16);
    pm.setPadNote(3, 90);
    REQUIRE(kit[3].note == 90);          // the kit is written along

    kit.reset();                         // under ASan a lookup of the kit fails
    REQUIRE(pm.getPadForMidiNote(65) == 5);
    REQUIRE(pm.getPadForMidiNote(90) == 3);
    REQUIRE(pm.getMidiNoteForPad(3) == 90);

    pm.loadPadConfig(nullptr, 0);
    pm.setPadNote(3, 91);
    REQUIRE(pm.getPadNote(3) == 91);
    REQUIRE(pm.getPadNote(5) == 65);
}

TEST_CASE("PadManager: withPadsHeld() keeps pad callbacks out", "[pad]") {
    test::CoreTestPlatform platform;
    REQUIRE(platform.init());
    auto& pm = platform.padManager;

    struct Reader : DummyPadLogic {
        std::atomic<bool> held{false}, inside{false};
        std::atomic<int> presses{0}, overlaps{0};
        void onPadPress(PadManager&, uint8_t, uint8_t) override {
            inside = true;
            if (held) ++overlaps;
            std::this_thread::sleep_for(std::chrono::microseconds(200));
            if (held) ++overlaps;
            inside = false;
            ++presses;
        }
    };
    auto logic = std::make_shared<Reader>();
    pm.registerPadLogic("Reader", logic);
    pm.setActivePadLogic("Reader");

    std::atomic<bool> stop{false};
    std::thread midi([&] {
        while (!stop) { pm.handlePadPress(0, 100); pm.handlePadRelease(0); }
    });
    while (logic->presses == 0) std::this_thread::yield();
    for (int i = 0; i < 20; ++i) {
        pm.withPadsHeld([&] {
            logic->held = true;
            if (logic->inside) ++logic->overlaps;
            std::this_thread::sleep_for(std::chrono::microseconds(300));
            logic->held = false;
        });
        std::this_thread::sleep_for(std::chrono::microseconds(300));
    }
    stop = true;
    midi.join();
    REQUIRE(logic->overlaps == 0);
}
