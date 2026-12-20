// SPDX-License-Identifier: GPL-3.0-or-later
// The descriptors and keys are the STM firmware's test/hid_mouse and
// test/hid_keyboard cases; the frames are what its mouse.c / keyboard.c send.
#include <catch2/catch_test_macros.hpp>

#include "crosspad/input/HidHostInput.hpp"
#include "crosspad/protocol/SysExProtocol.h"

#include <vector>

using namespace crosspad::hid;

namespace {

/* 2.4 GHz receiver shape: report ID 1, 5 buttons, 12-bit X/Y, wheel, AC pan;
 * a consumer-control collection (report ID 3) after it. */
const uint8_t kRid12[] = {
    0x05,0x01, 0x09,0x02, 0xA1,0x01, 0x85,0x01, 0x09,0x01, 0xA1,0x00,
    0x05,0x09, 0x19,0x01, 0x29,0x05, 0x15,0x00, 0x25,0x01, 0x95,0x05, 0x75,0x01, 0x81,0x02,
    0x95,0x01, 0x75,0x03, 0x81,0x01,
    0x05,0x01, 0x16,0x01,0xF8, 0x26,0xFF,0x07, 0x75,0x0C, 0x95,0x02, 0x09,0x30, 0x09,0x31, 0x81,0x06,
    0x15,0x81, 0x25,0x7F, 0x75,0x08, 0x95,0x01, 0x09,0x38, 0x81,0x06,
    0x05,0x0C, 0x0A,0x38,0x02, 0x95,0x01, 0x81,0x06,
    0xC0, 0xC0,
    0x05,0x0C, 0x09,0x01, 0xA1,0x01, 0x85,0x03, 0x75,0x10, 0x95,0x01, 0x15,0x01, 0x26,0x8C,0x02,
    0x19,0x01, 0x2A,0x8C,0x02, 0x81,0x00, 0xC0,
};

/* Plain 3-button mouse, no report IDs, 8-bit X/Y/wheel. */
const uint8_t kPlain[] = {
    0x05,0x01, 0x09,0x02, 0xA1,0x01, 0x09,0x01, 0xA1,0x00,
    0x05,0x09, 0x19,0x01, 0x29,0x03, 0x15,0x00, 0x25,0x01, 0x95,0x03, 0x75,0x01, 0x81,0x02,
    0x95,0x01, 0x75,0x05, 0x81,0x03,
    0x05,0x01, 0x09,0x30, 0x09,0x31, 0x09,0x38, 0x15,0x81, 0x25,0x7F, 0x75,0x08, 0x95,0x03, 0x81,0x06,
    0xC0, 0xC0,
};

/* Keyboard (report ID 1) before the mouse (report ID 2): offsets per ID. */
const uint8_t kCombo[] = {
    0x05,0x01, 0x09,0x06, 0xA1,0x01, 0x85,0x01, 0x05,0x07, 0x19,0xE0, 0x29,0xE7, 0x15,0x00, 0x25,0x01,
    0x75,0x01, 0x95,0x08, 0x81,0x02, 0x95,0x01, 0x75,0x08, 0x81,0x01, 0xC0,
    0x05,0x01, 0x09,0x02, 0xA1,0x01, 0x85,0x02, 0x09,0x01, 0xA1,0x00,
    0x05,0x09, 0x19,0x01, 0x29,0x03, 0x15,0x00, 0x25,0x01, 0x95,0x03, 0x75,0x01, 0x81,0x02,
    0x95,0x01, 0x75,0x05, 0x81,0x03,
    0x05,0x01, 0x09,0x30, 0x09,0x31, 0x16,0x00,0x80, 0x26,0xFF,0x7F, 0x75,0x10, 0x95,0x02, 0x81,0x06,
    0x09,0x38, 0x15,0x81, 0x25,0x7F, 0x75,0x08, 0x95,0x01, 0x81,0x06,
    0xC0, 0xC0,
};

/* A keyboard alone: no mouse. */
const uint8_t kKbd[] = {
    0x05,0x01, 0x09,0x06, 0xA1,0x01, 0x05,0x07, 0x19,0xE0, 0x29,0xE7, 0x15,0x00, 0x25,0x01,
    0x75,0x01, 0x95,0x08, 0x81,0x02, 0xC0,
};

/* Plain mouse whose first Input item claims 65535 one-bit buttons. */
const uint8_t kHuge[] = {
    0x05,0x01, 0x09,0x02, 0xA1,0x01, 0x09,0x01, 0xA1,0x00,
    0x05,0x09, 0x19,0x01, 0x29,0x03, 0x96,0xFF,0xFF, 0x75,0x01, 0x81,0x02,
    0x05,0x01, 0x09,0x30, 0x09,0x31, 0x95,0x02, 0x75,0x08, 0x81,0x06,
    0xC0, 0xC0,
};

constexpr uint8_t SHIFT = 0x02, RSHIFT = 0x20, LCTRL = 0x01, ALTGR = 0x40;

struct Frames {
    std::vector<std::vector<uint8_t>> all;
    static void sink(const uint8_t* f, unsigned n, void* ctx)
    {
        static_cast<Frames*>(ctx)->all.emplace_back(f, f + n);
    }
    std::vector<std::vector<uint8_t>> of(uint8_t cmd) const
    {
        std::vector<std::vector<uint8_t>> r;
        for (auto& f : all) if (f.size() > 2 && f[2] == cmd) r.push_back(f);
        return r;
    }
};

int mouseX(const std::vector<uint8_t>& f) { return (f[4] << 7) | f[5]; }
int mouseY(const std::vector<uint8_t>& f) { return (f[6] << 7) | f[7]; }
int mouseSteps(const std::vector<uint8_t>& f) { int s = f[8] & 0x7F; return (s & 0x40) ? s - 0x80 : s; }
uint16_t keyCode(const std::vector<uint8_t>& f) { return (uint16_t)((f[3] << 7) | f[4]); }

std::vector<uint8_t> kbdRep(uint8_t mods, std::initializer_list<uint8_t> keys)
{
    std::vector<uint8_t> r(8, 0);
    r[0] = mods;
    size_t i = 2;
    for (uint8_t k : keys) r[i++] = k;
    return r;
}

} // namespace

TEST_CASE("HID mouse descriptors give the STM's layouts", "[hid]")
{
    MouseLayout l;
    MouseReport r;

    REQUIRE(parseMouse(kRid12, sizeof kRid12, l));
    CHECK(l.reportId == 1);
    CHECK((l.btn[0].off == 0 && l.btn[1].off == 1 && l.btn[2].off == 2));
    CHECK((l.x.off == 8 && l.x.size == 12 && l.x.sgn));
    CHECK((l.y.off == 20 && l.y.size == 12));
    CHECK((l.wheel.off == 32 && l.wheel.size == 8));
    const uint8_t rep1[] = {0x01, 0x05, 0xFD, 0x5F, 0x00, 0xFF, 0x00};
    REQUIRE(decodeMouse(l, rep1, sizeof rep1, r));
    CHECK((r.dx == -3 && r.dy == 5 && r.wheel == -1 && r.buttons == 0x05));
    const uint8_t rep3[] = {0x03, 0xE9, 0x00};
    CHECK_FALSE(decodeMouse(l, rep3, sizeof rep3, r));

    REQUIRE(parseMouse(kPlain, sizeof kPlain, l));
    CHECK((l.reportId == 0 && l.x.off == 8 && l.y.off == 16 && l.wheel.off == 24));
    const uint8_t repP[] = {0x02, 0x10, 0xF0, 0x01};
    REQUIRE(decodeMouse(l, repP, sizeof repP, r));
    CHECK((r.buttons == 0x02 && r.dx == 16 && r.dy == -16 && r.wheel == 1));

    REQUIRE(parseMouse(kCombo, sizeof kCombo, l));
    CHECK((l.reportId == 2 && l.x.off == 8 && l.x.size == 16 && l.y.off == 24 && l.wheel.off == 40));

    CHECK_FALSE(parseMouse(kKbd, sizeof kKbd, l));

    l = bootMouseLayout();
    const uint8_t boot3[] = {0x01, 0xFE, 0x02};
    REQUIRE(decodeMouse(l, boot3, sizeof boot3, r));
    CHECK((r.buttons == 1 && r.dx == -2 && r.dy == 2 && r.wheel == 0));

    CHECK_FALSE(parseMouse(kPlain, 7, l));
    REQUIRE(parseMouse(kHuge, sizeof kHuge, l));
    CHECK((l.btn[0].off == 0 && l.btn[2].off == 2));
}

TEST_CASE("HID keys translate as on the STM", "[hid]")
{
    CHECK(translateKey(0x04, 0, false) == 'a');
    CHECK(translateKey(0x1D, 0, false) == 'z');
    CHECK(translateKey(0x04, SHIFT, false) == 'A');
    CHECK(translateKey(0x14, RSHIFT, false) == 'Q');
    CHECK(translateKey(0x04, 0, true) == 'A');
    CHECK(translateKey(0x04, SHIFT, true) == 'a');
    CHECK(translateKey(0x1E, 0, false) == '1');
    CHECK(translateKey(0x27, 0, false) == '0');
    CHECK(translateKey(0x1F, SHIFT, false) == '@');
    CHECK(translateKey(0x1F, 0, true) == '2');
    CHECK(translateKey(0x2D, 0, false) == '-');
    CHECK(translateKey(0x2D, SHIFT, false) == '_');
    CHECK(translateKey(0x31, 0, false) == '\\');
    CHECK(translateKey(0x33, 0, false) == ';');
    CHECK(translateKey(0x34, SHIFT, false) == '"');
    CHECK(translateKey(0x38, 0, false) == '/');
    CHECK(translateKey(0x38, SHIFT, false) == '?');
    CHECK(translateKey(0x2C, 0, false) == ' ');
    CHECK(translateKey(0x28, 0, false) == kCodeEnter);
    CHECK(translateKey(0x58, 0, false) == kCodeEnter);
    CHECK(translateKey(0x59, 0, false) == '1');
    CHECK(translateKey(0x63, 0, false) == '.');
    CHECK(translateKey(0x2A, 0, false) == kCodeBackspace);
    CHECK(translateKey(0x2B, 0, false) == kCodeNext);
    CHECK(translateKey(0x2B, SHIFT, false) == kCodePrev);
    CHECK(translateKey(0x52, 0, false) == kCodeUp);
    CHECK(translateKey(0x50, 0, false) == kCodeLeft);
    CHECK(translateKey(0x4C, 0, false) == kCodeDel);
    CHECK(translateKey(0x04, ALTGR, false) == 0x105);
    CHECK(translateKey(0x04, ALTGR | SHIFT, false) == 0x104);
    CHECK(translateKey(0x12, ALTGR, false) == 0xF3);
    CHECK(translateKey(0x12, ALTGR | SHIFT, false) == 0xD3);
    CHECK(translateKey(0x1B, ALTGR, false) == 0x17A);
    CHECK(translateKey(0x1D, ALTGR, false) == 0x17C);
    CHECK(translateKey(0x0F, ALTGR, true) == 0x141);
    CHECK(translateKey(0x05, ALTGR, false) == 0);
    CHECK(translateKey(0x06, LCTRL, false) == 0);
    CHECK(translateKey(0x50, LCTRL, false) == kCodeLeft);
    CHECK(translateKey(kKeyEsc, 0, false) == 0);
    CHECK(translateKey(kKeyCaps, 0, false) == 0);
    CHECK(translateKey(0x3A, 0, false) == 0);
    CHECK(translateKey(0xE0, 0, false) == 0);
    CHECK(keyPad(0x1D) == 0);
    CHECK(keyPad(0x19) == 3);
    CHECK(keyPad(0x04) == 4);
    CHECK(keyPad(0x15) == 11);
    CHECK(keyPad(0x1E) == 12);
    CHECK(keyPad(0x21) == 15);
    CHECK(keyPad(0x22) < 0);
    CHECK(keyPad(0x17) < 0);
}

TEST_CASE("A hosted mouse sends the STM's mouse frames", "[hid]")
{
    Frames fr;
    HidHostInput in(&Frames::sink, &fr);
    const MouseLayout l = bootMouseLayout();

    SECTION("first report attaches, centred; a move waits for the throttle") {
        const uint8_t mv[] = {0x00, 0x04, 0x00};   // dx 4 (slow: half a pixel per count)
        in.mouseReport(l, mv, sizeof mv, 1000);
        CHECK(in.mouseAttached());
        CHECK(fr.all.empty());
        in.loop(1000);
        REQUIRE(fr.of(CROSSPAD_CMD_MOUSE).size() == 1);
        const auto f = fr.all.back();
        CHECK(f.size() == 10);
        CHECK(f[3] == 0x01);
        CHECK(mouseX(f) == 162);
        CHECK(mouseY(f) == 120);
        in.mouseReport(l, mv, sizeof mv, 1002);
        in.loop(1005);
        CHECK(fr.all.size() == 1);
        in.loop(1010);
        REQUIRE(fr.all.size() == 2);
        CHECK(mouseX(fr.all.back()) == 164);
    }

    SECTION("left and middle edges and the wheel go at once") {
        const uint8_t down[] = {0x05, 0x00, 0x00, 0x01};   // L+M, wheel away
        in.mouseReport(l, down, sizeof down, 1000);
        REQUIRE(fr.all.size() == 1);
        CHECK(fr.all[0][3] == (0x01 | 0x02 | 0x04));
        CHECK(mouseSteps(fr.all[0]) == -1);
    }

    SECTION("a fast move gets a whole pixel per count, clamped at the edge") {
        const uint8_t fast[] = {0x00, 0x7F, 0x81};          // dx 127, dy -127
        for (int i = 0; i < 3; i++) in.mouseReport(l, fast, sizeof fast, 1000);
        in.loop(1010);
        const auto f = fr.all.back();
        CHECK(mouseX(f) == 319);
        CHECK(mouseY(f) == 0);
    }

    SECTION("heartbeat every second, detach clears bit0") {
        const uint8_t still[] = {0x00, 0x00, 0x00};
        in.mouseReport(l, still, sizeof still, 1000);
        in.loop(1010);
        const size_t n = fr.all.size();
        in.loop(1500);
        CHECK(fr.all.size() == n);
        in.loop(2010);
        CHECK(fr.all.size() == n + 1);
        in.mouseDetach();
        CHECK_FALSE(in.mouseAttached());
        CHECK((fr.all.back()[3] & 0x01) == 0);
    }

    SECTION("the right button is back, held at least 100 ms") {
        CHECK_FALSE(in.backHeld(0));
        const uint8_t rmb[] = {0x02, 0x00, 0x00};
        const uint8_t up[]  = {0x00, 0x00, 0x00};
        in.mouseReport(l, rmb, sizeof rmb, 5000);
        CHECK(in.backHeld(5000));
        in.mouseReport(l, up, sizeof up, 5010);
        CHECK(in.backHeld(5050));
        CHECK_FALSE(in.backHeld(5100));
        CHECK(fr.all.empty());   // not a left/middle edge: nothing at once
    }
}

TEST_CASE("A hosted keyboard sends the STM's key frames", "[hid]")
{
    Frames fr;
    HidHostInput in(&Frames::sink, &fr);

    SECTION("no frames before attach") {
        const auto r = kbdRep(0, {0x04});
        in.keyboardReport(r.data(), 8, 0);
        CHECK(fr.all.empty());
    }

    in.keyboardAttach(0);

    SECTION("a key types once, then repeats after 500 ms every 33 ms") {
        const auto a = kbdRep(0, {0x04});
        in.keyboardReport(a.data(), 8, 1000);
        REQUIRE(fr.of(CROSSPAD_CMD_KEY).size() == 1);
        CHECK(keyCode(fr.of(CROSSPAD_CMD_KEY)[0]) == 'a');
        CHECK(fr.of(CROSSPAD_CMD_KEY_PAD).size() == 1);   // A is pad 4
        CHECK(fr.of(CROSSPAD_CMD_KEY_PAD)[0][3] == 4);
        in.loop(1499);
        CHECK(fr.of(CROSSPAD_CMD_KEY).size() == 1);
        in.loop(1500);
        in.loop(1533);
        CHECK(fr.of(CROSSPAD_CMD_KEY).size() == 3);
        const auto none = kbdRep(0, {});
        in.keyboardReport(none.data(), 8, 1540);
        in.loop(2000);
        CHECK(fr.of(CROSSPAD_CMD_KEY).size() == 3);
        CHECK(fr.of(CROSSPAD_CMD_KEY_PAD).back()[4] == 0);
    }

    SECTION("Enter does not repeat") {
        const auto e = kbdRep(0, {0x28});
        in.keyboardReport(e.data(), 8, 1000);
        in.loop(2000);
        CHECK(fr.of(CROSSPAD_CMD_KEY).size() == 1);
    }

    SECTION("Caps Lock toggles, AltGr types Polish") {
        const auto caps = kbdRep(0, {kKeyCaps});
        const auto none = kbdRep(0, {});
        const auto a = kbdRep(0, {0x04});
        const auto ag = kbdRep(ALTGR, {0x04});
        in.keyboardReport(caps.data(), 8, 1000);
        in.keyboardReport(none.data(), 8, 1010);
        in.keyboardReport(a.data(), 8, 1020);
        in.keyboardReport(none.data(), 8, 1030);
        in.keyboardReport(ag.data(), 8, 1040);
        const auto keys = fr.of(CROSSPAD_CMD_KEY);
        REQUIRE(keys.size() == 2);
        CHECK(keyCode(keys[0]) == 'A');
        CHECK(keyCode(keys[1]) == 0x104);
    }

    SECTION("Escape is back and types nothing") {
        const auto esc = kbdRep(0, {kKeyEsc});
        const auto none = kbdRep(0, {});
        CHECK_FALSE(in.backHeld(1000));
        in.keyboardReport(esc.data(), 8, 1000);
        CHECK(in.backHeld(1000));
        in.keyboardReport(none.data(), 8, 1020);
        CHECK(in.backHeld(1050));
        CHECK_FALSE(in.backHeld(1100));
        CHECK(fr.of(CROSSPAD_CMD_KEY).empty());
    }

    SECTION("phantom state (usage 0x01) is ignored; detach releases held pads") {
        const auto phantom = kbdRep(0, {0x01, 0x01, 0x01, 0x01, 0x01, 0x01});
        in.keyboardReport(phantom.data(), 8, 1000);
        CHECK(fr.all.empty());
        const auto zx = kbdRep(0, {0x1D, 0x1B});
        in.keyboardReport(zx.data(), 8, 1010);
        fr.all.clear();
        in.keyboardDetach();
        const auto pads = fr.of(CROSSPAD_CMD_KEY_PAD);
        REQUIRE(pads.size() == 2);
        CHECK((pads[0][3] == 0 && pads[0][4] == 0));
        CHECK((pads[1][3] == 1 && pads[1][4] == 0));
        CHECK_FALSE(in.keyboardAttached());
    }
}
