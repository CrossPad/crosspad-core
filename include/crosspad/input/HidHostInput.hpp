// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/*
 * A USB mouse and keyboard hosted by the board itself, turned into the frames
 * the STM sends for the ones it hosts on its own port (CROSSPAD_CMD_MOUSE,
 * CROSSPAD_CMD_KEY, CROSSPAD_CMD_KEY_PAD). A platform that hosts HID feeds
 * the reports here and hands each frame to Stm32MessageHandler::handleMessage,
 * so the cursor, the wheel as encoder steps, typing and the pad block behave
 * the same on either port. The STM firmware's hid_mouse.c, hid_keyboard.c,
 * mouse.c and keyboard.c are the reference; the numbers below are theirs.
 *
 * The right mouse button and Escape are the power button's bit there: here
 * backHeld() says the same, for the platform to OR into its power-button
 * sampling (click = back, hold = drawer).
 */

#include <cstdint>

namespace crosspad::hid {

/// Where a field sits in an input report, after the report ID byte.
struct Field {
    uint16_t off  = 0;   ///< bit offset
    uint8_t  size = 0;   ///< bits; 0 = the report has no such field
    bool     sgn  = false;
};

/// A mouse's buttons (left, right, middle), X, Y and wheel.
struct MouseLayout {
    uint8_t reportId = 0;   ///< 0 = the device uses no report IDs
    Field   btn[3];
    Field   x, y, wheel;
};

struct MouseReport {
    int16_t dx = 0, dy = 0;
    int8_t  wheel = 0;      ///< + = away from the user
    uint8_t buttons = 0;    ///< bit0 left, bit1 right, bit2 middle
};

/// True when the report descriptor holds a Generic Desktop Mouse collection with X and Y.
bool parseMouse(const uint8_t* desc, uint16_t len, MouseLayout& out);
/// The boot protocol's fixed layout (a 4th byte is the wheel when sent).
MouseLayout bootMouseLayout();
/// False for a report of another report ID or one too short for X and Y.
bool decodeMouse(const MouseLayout& l, const uint8_t* rep, uint16_t len, MouseReport& out);

// Keyboard (boot protocol: modifiers, reserved, six usages).
constexpr uint8_t kKeyCaps   = 0x39;
constexpr uint8_t kKeyEsc    = 0x29;
constexpr uint8_t kModCtrl   = 0x11;   ///< left | right
constexpr uint8_t kModShift  = 0x22;
constexpr uint8_t kModGui    = 0x88;
constexpr uint8_t kModAltGr  = 0x40;   ///< right Alt

/// LVGL key codes the ESP types unchanged (lv_key_t).
enum : uint16_t {
    kCodeHome = 2, kCodeEnd = 3, kCodeBackspace = 8, kCodeNext = 9, kCodeEnter = 10,
    kCodePrev = 11, kCodeUp = 17, kCodeDown = 18, kCodeRight = 19, kCodeLeft = 20, kCodeDel = 127,
};

/// What a key types: printable ASCII, an LVGL key code, or from 0x80 a Unicode
/// code point. US layout plus the Polish programmer layout's AltGr letters.
/// 0 = nothing (a modifier, Escape, an unmapped key, a Ctrl chord).
uint16_t translateKey(uint8_t usage, uint8_t mods, bool caps);
/// The pad a key of the 4x4 block plays, by position: Z X C V pads 0..3,
/// A S D F 4..7, Q W E R 8..11, 1 2 3 4 12..15. -1 = not in the block.
int8_t keyPad(uint8_t usage);

/// The stateful half: cursor, wheel, key auto-repeat, frames out.
class HidHostInput {
public:
    using Sink = void (*)(const uint8_t* frame, unsigned len, void* ctx);

    static constexpr int      kScreenW        = 320;
    static constexpr int      kScreenH        = 240;
    static constexpr uint32_t kMouseTxMinMs   = 10;
    static constexpr uint32_t kHeartbeatMs    = 1000;
    static constexpr uint32_t kBackMinMs      = 100;   ///< a click shorter than a power-button sample still counts
    static constexpr uint32_t kRepeatDelayMs  = 500;
    static constexpr uint32_t kRepeatMs       = 33;

    HidHostInput(Sink sink, void* ctx) : sink_(sink), ctx_(ctx) {}

    /// One interrupt IN report of a mouse interface; the first one makes the
    /// mouse attached, cursor centred.
    void mouseReport(const MouseLayout& l, const uint8_t* rep, uint16_t len, uint32_t nowMs);
    void mouseDetach();

    void keyboardAttach(uint32_t nowMs);
    void keyboardDetach();
    void keyboardReport(const uint8_t* rep, uint16_t len, uint32_t nowMs);

    /// Pending moves, the heartbeat and auto-repeat. Call every few ms.
    void loop(uint32_t nowMs);

    /// The right button or Escape: the power button's bit.
    bool backHeld(uint32_t nowMs) const;

    bool mouseAttached() const { return mAttached_; }
    bool keyboardAttached() const { return kAttached_; }

private:
    void sendMouse(uint32_t nowMs);
    void sendKey(uint16_t code);
    void sendPad(uint8_t usage, bool down);

    Sink  sink_;
    void* ctx_;

    bool     mAttached_ = false, mDirty_ = false;
    uint8_t  mButtons_ = 0;
    int16_t  mSteps_ = 0;          ///< wheel steps not yet sent
    int32_t  xq_ = 0, yq_ = 0;     ///< position in quarter pixels
    uint32_t mTx_ = 0, rmb_ = 0;
    bool     rmbEver_ = false;

    bool     kAttached_ = false, caps_ = false, esc_ = false;
    uint8_t  keys_[6] = {};
    uint8_t  mods_ = 0;
    uint8_t  repUsage_ = 0;
    uint32_t repT_ = 0, escT_ = 0;
    bool     escEver_ = false;
};

} // namespace crosspad::hid
