// SPDX-License-Identifier: GPL-3.0-or-later
// What one pad hit does on its way through PadManager, MidiInputHandler and
// PadLedController, pinned case by case.
#include <catch2/catch_test_macros.hpp>

#include "test_helpers.hpp"
#include "crosspad/midi/MidiInputHandler.hpp"
#include "crosspad/pad/IPadLogicHandler.hpp"

#include <functional>
#include <future>
#include <memory>
#include <thread>

using namespace crosspad;
using Msg = test::RecordingMidiOutput::Msg;

namespace {

struct Seen { int on = 0, off = 0, pressed = 0, released = 0; };

void count(const void*, EventType type, void* ctx) {
    auto& s = *static_cast<Seen*>(ctx);
    if (type == EventType::NoteOn) ++s.on;
    if (type == EventType::NoteOff) ++s.off;
    if (type == EventType::PadPressed) ++s.pressed;
    if (type == EventType::PadReleased) ++s.released;
}

/// A platform whose bus events are counted; the keypad settings go back after.
struct Rig {
    test::CoreTestPlatform p;
    Seen seen;
    CrosspadSettings* settings = CrosspadSettings::getInstance();
    KeypadSettings saved = settings->keypad;
    uint8_t savedBrightness = settings->RGBbrightness;

    Rig() {
        REQUIRE(p.init());
        settings->keypad = KeypadSettings{};
        settings->RGBbrightness = 255;
        for (auto t : {EventType::NoteOn, EventType::NoteOff, EventType::PadPressed, EventType::PadReleased})
            p.eventBus.subscribe(t, count, &seen);
    }
    ~Rig() {
        settings->keypad = saved;
        settings->RGBbrightness = savedBrightness;
    }

    void midiOut(IMidiOutput& out) {
        p.padManager.init(p.padLedController, p.padAnimator, out, p.eventBus, settings, &p.status);
    }
    void base(std::shared_ptr<IPadLogicHandler> logic) {
        p.padManager.registerPadLogic("Base", std::move(logic));
        p.padManager.setBasePadLogic("Base");
    }
    int light(int pad) const {
        const RgbColor c = p.ledStrip.pixels[pad];
        return c.R + c.G + c.B;
    }
};

struct PressLogic : IPadLogicHandler {
    std::function<void(PadManager&, uint8_t, uint8_t)> press;
    std::function<void(PadManager&, uint8_t)> release;
    void onActivate(PadManager&) override {}
    void onDeactivate(PadManager&) override {}
    void onPadPress(PadManager& pm, uint8_t pad, uint8_t velocity) override { if (press) press(pm, pad, velocity); }
    void onPadRelease(PadManager& pm, uint8_t pad) override { if (release) release(pm, pad); }
    void onPadPressure(PadManager&, uint8_t, uint8_t) override {}
};

} // namespace

TEST_CASE("input path: the default path sends velocity 127 whatever was played", "[input-path]") {
    Rig r;
    test::RecordingMidiOutput out;
    r.midiOut(out);
    r.p.padManager.handlePadPress(0, 30);
    REQUIRE(out.count() == 1);
    CHECK(out.msgs[0].velocity == 127);
}

TEST_CASE("input path: by default the bus gets a NoteOn and never its NoteOff", "[input-path]") {
    Rig r;
    CHECK_FALSE(r.settings->keypad.noteOffOnRelease);
    r.p.padManager.handlePadPress(0, 30);
    r.p.padManager.handlePadRelease(0);
    CHECK(r.seen.on == 1);
    CHECK(r.seen.off == 0);
    CHECK(r.seen.released == 0);
}

TEST_CASE("input path: under any pad logic no pad event is posted, lastPlayerPress() tells", "[input-path]") {
    Rig r;
    r.base(std::make_shared<PressLogic>());
    const uint32_t before = r.p.padManager.lastPlayerPress();
    r.p.padManager.handlePadPress(0, 90, EventSource::SequencerCallback);
    CHECK(r.p.padManager.lastPlayerPress() == before);
    for (uint8_t i = 0; i < 10; ++i) {
        r.p.padManager.handlePadPress(i, 90);
        r.p.padManager.handlePadRelease(i);
    }
    CHECK(r.seen.pressed == 0);
    CHECK(r.seen.on == 0);
    CHECK(r.p.padManager.lastPlayerPress() != before);
}

TEST_CASE("input path: a press without pressure lights by its velocity", "[input-path][led]") {
    Rig r;
    auto& pm = r.p.padManager;
    pm.setPressedColor(RgbColor(200, 100, 0));

    pm.notifyNoteOn(0, 127);
    CHECK(r.light(0) == 300);
    pm.notifyNoteOff(0);
    pm.notifyNoteOn(0, 40);
    const int soft = r.light(0);
    CHECK(soft > 60);
    CHECK(soft < 150);

    SECTION("then the pressure leads, down to none") {
        pm.notifyPadPressure(0, 100);
        CHECK(r.light(0) > soft);
        pm.notifyPadPressure(0, 0);
        CHECK(r.light(0) < 20);
    }

    SECTION("the last press's pressure is not the next one's") {
        pm.notifyPadPressure(0, 5);
        pm.notifyNoteOff(0);
        pm.notifyPadPressure(0, 3);   // on the wire behind the release
        pm.notifyNoteOn(0, 127);
        CHECK(r.light(0) == 300);
    }
}

TEST_CASE("input path: a press keeps its source while another thread hits the same pad", "[input-path]") {
    Rig r;
    auto logic = std::make_shared<PressLogic>();
    std::promise<void> in, go;
    std::atomic<int> n{0};
    EventSource first = EventSource::System, second = EventSource::System;
    PadPerformance firstAs, secondAs;
    logic->press = [&](PadManager& pm, uint8_t pad, uint8_t) {
        if (n++ == 0) {
            in.set_value();
            go.get_future().wait();
            first = pm.pressSource(pad);
            firstAs = pm.pressPerformance(pad);
        } else {
            second = pm.pressSource(pad);
            secondAs = pm.pressPerformance(pad);
        }
    };
    r.base(logic);
    PadPerformance levels;
    levels.levels = PadLevels::Pitch;
    levels.source = 6;
    std::thread seq([&] { r.p.padManager.handlePadPress(3, 90, EventSource::SequencerCallback, levels); });
    in.get_future().wait();
    r.p.padManager.handlePadPress(3, 90, EventSource::PadManager);
    go.set_value();
    seq.join();
    CHECK(first == EventSource::SequencerCallback);
    CHECK(firstAs.pack() == levels.pack());
    CHECK(second == EventSource::PadManager);
    CHECK(secondAs.plain());
    CHECK(r.p.padManager.pressSource(3) == EventSource::PadManager);   // outside a callback: the last one
}

TEST_CASE("input path: a pad that plays another one keeps its own source", "[input-path]") {
    Rig r;
    auto logic = std::make_shared<PressLogic>();
    EventSource inner = EventSource::System, outer = EventSource::System;
    logic->press = [&](PadManager& pm, uint8_t pad, uint8_t v) {
        if (pad != 3) { inner = pm.pressSource(3); return; }
        pm.handlePadPress(4, v, EventSource::App);
        outer = pm.pressSource(3);
    };
    r.base(logic);
    r.p.padManager.handlePadPress(3, 90, EventSource::MidiInput);
    CHECK(inner == EventSource::MidiInput);
    CHECK(outer == EventSource::MidiInput);
}

TEST_CASE("input path: a take's release sounds off what its own press sounded as", "[input-path]") {
    Rig r;
    auto logic = std::make_shared<PressLogic>();
    PadPerformance released;
    logic->release = [&](PadManager& pm, uint8_t pad) { released = pm.pressPerformance(pad); };
    r.base(logic);
    PadPerformance levels;
    levels.levels = PadLevels::Pitch;
    levels.source = 6;
    r.p.padManager.handlePadPress(3, 90, EventSource::SequencerCallback, levels);
    r.p.padManager.handlePadPress(3, 90);   // a finger on the pad, plain
    r.p.padManager.handlePadRelease(3, EventSource::SequencerCallback);
    CHECK(released.pack() == levels.pack());
}

TEST_CASE("input path: a note is not sent back to the port it came from", "[input-path]") {
    Rig r;
    r.settings->keypad.send2STM = r.settings->keypad.send2USB = r.settings->keypad.send2BLE = true;
    test::RecordingMidiOutput stm, usb, ble;
    MidiInputHandler router;
    router.init(r.p.padManager, r.p.eventBus, r.settings);
    router.setStm32Output(&stm);
    router.setUsbOutput(&usb);
    router.setBleOutput(&ble);
    r.midiOut(router);
    auto& pm = r.p.padManager;

    const struct { MidiPort port; test::RecordingMidiOutput* own; } ports[] = {
        {MidiPort::Stm32, &stm}, {MidiPort::Usb, &usb}, {MidiPort::Ble, &ble}};
    for (const auto& from : ports) {
        stm.clear(); usb.clear(); ble.clear();
        {
            const MidiPortScope handling(from.port);
            pm.handlePadPress(0, 90, EventSource::MidiInput);
            // A finger meanwhile, on its own thread: out of every port.
            std::thread([&] { pm.handlePadPress(5, 90); }).join();
        }
        CHECK(MidiPortScope::current() == MidiPort::None);
        for (const auto& p : ports) {
            INFO("from " << int(from.port) << " to " << int(p.port));
            CHECK(p.own->count() == (p.port == from.port ? 1u : 2u));
        }
    }

    SECTION("nor by the two forwards") {
        auto& routing = r.settings->esp32Routing;
        const auto saved = routing;
        routing.BLE2Midi = routing.Midi2BLE = true;
        stm.clear(); ble.clear();
        {
            const MidiPortScope handling(MidiPort::Stm32);
            router.handleNoteOn(3, 100, 90);
            router.handleControlChange(3, 7, 90);
        }
        {
            const MidiPortScope handling(MidiPort::Ble);
            router.handleSampleControlChange(3, 7, 90);
        }
        CHECK(stm.count() == 0);
        CHECK(ble.count() == 0);
        routing = saved;
    }

    SECTION("SysEx answers go to whoever asked") {
        const MidiPortScope handling(MidiPort::Usb);
        const uint8_t f[] = {0xF0, 0x7D, 0xF7};
        router.sendSysEx(f, sizeof f);
        CHECK(usb.sysex == 1);
    }
}

TEST_CASE("input path: pressure goes to BLE on the note its hit went out with", "[input-path]") {
    Rig r;
    r.settings->keypad.send2BLE = true;
    test::RecordingMidiOutput ble;
    MidiInputHandler router;
    router.init(r.p.padManager, r.p.eventBus, r.settings);
    router.setBleOutput(&ble);
    r.midiOut(router);
    auto logic = std::make_shared<PressLogic>();   // a kit whose pad 4 plays note 62 on channel 10
    logic->press = [&](PadManager&, uint8_t, uint8_t v) { router.sendNoteOn(62, v, 9); };
    logic->release = [&](PadManager&, uint8_t) { router.sendNoteOff(62, 0, 9); };
    r.base(logic);

    router.handlePadPressure(4, 50);
    CHECK(ble.count() == 0);   // no hit, no note to press on

    r.p.padManager.handlePadPress(4, 90);
    router.handlePadPressure(4, 50);
    REQUIRE(ble.count() == 2);
    CHECK(ble.msgs[1].type == Msg::Aftertouch);
    CHECK(ble.msgs[1].note == 62);
    CHECK(ble.msgs[1].channel == 9);
    CHECK(ble.msgs[1].value == 50);

    // The pattern's hit on the pad is not the finger's note.
    logic->press = [&](PadManager&, uint8_t, uint8_t v) { router.sendNoteOn(70, v, 9); };
    r.p.padManager.handlePadPress(4, 90, EventSource::SequencerCallback);
    ble.clear();
    router.handlePadPressure(4, 51);
    REQUIRE(ble.count() == 1);
    CHECK(ble.msgs[0].note == 62);

    SECTION("released") {
        r.p.padManager.handlePadRelease(4);
        ble.clear();
        router.handlePadPressure(4, 20);
        CHECK(ble.count() == 0);
    }
    SECTION("the next hit sends no note") {
        logic->release = nullptr;   // nor did this one's release
        logic->press = nullptr;
        r.p.padManager.handlePadRelease(4);
        router.beginPadPress(4);
        r.p.padManager.handlePadPress(4, 90);
        ble.clear();
        router.handlePadPressure(4, 20);
        CHECK(ble.count() == 0);
    }
    SECTION("the hits do not go to BLE") {
        r.settings->keypad.send2BLE = false;
        logic->press = [&](PadManager&, uint8_t, uint8_t v) { router.sendNoteOn(62, v, 9); };
        r.p.padManager.handlePadPress(4, 90);
        ble.clear();
        router.handlePadPressure(4, 20);
        CHECK(ble.count() == 0);
    }
}

TEST_CASE("input path: pressure by note lights nothing", "[input-path]") {
    Rig r;
    r.p.padManager.handlePadPress(0, 90);
    const int before = r.p.ledStrip.refreshCount;
    r.p.padManager.handleMidiAftertouch(0, r.p.padManager.getMidiNoteForPad(0), 127);
    CHECK(r.p.ledStrip.refreshCount == before);
}
