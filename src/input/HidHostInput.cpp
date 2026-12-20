// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/input/HidHostInput.hpp"
#include "crosspad/protocol/SysExProtocol.h"

#include <cstring>

namespace crosspad::hid {

namespace {

constexpr uint16_t kPageDesktop = 0x0001;
constexpr uint16_t kPageButton  = 0x0009;
constexpr uint32_t use(uint16_t page, uint32_t id) { return ((uint32_t)page << 16) | id; }
constexpr uint8_t  kMaxUsages = 8;
/* Usages looked at per Input item. Buttons 1..3 and X/Y/wheel sit at the start
 * of a usage range or list; a descriptor's Report Count (up to 65535) must not
 * set the loop length. */
constexpr uint16_t kMaxScan = 64;

void put(Field& f, uint16_t off, uint8_t size, int32_t lmin)
{
    if (f.size || size == 0 || size > 16) return;   // first one wins
    f.off  = off;
    f.size = size;
    f.sgn  = lmin < 0;
}

/* Bits LSB first; a field beyond the report reads 0. */
int32_t field(const Field& f, const uint8_t* d, uint16_t len)
{
    if (!f.size || (uint32_t)f.off + f.size > (uint32_t)len * 8u) return 0;
    uint32_t v = 0;
    for (uint8_t k = 0; k < f.size; k++) {
        const uint16_t bit = (uint16_t)(f.off + k);
        if ((d[bit >> 3] >> (bit & 7u)) & 1u) v |= 1u << k;
    }
    if (f.sgn && ((v >> (f.size - 1u)) & 1u)) v |= ~0u << f.size;
    return (int32_t)v;
}

int32_t clamp(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* Counts to pixels in quarters: a slow hand gets half a pixel per count, a
 * fast one a whole pixel, so the 320 px cross in about 4 cm at 1000 dpi and
 * still reach a 20 px button exactly. */
constexpr int32_t kGainSlowQ  = 2;
constexpr int32_t kGainFastQ  = 4;
constexpr int32_t kFastCounts = 6;
/* Wheel away from the user = the knob turned anticlockwise (back up a list). */
constexpr int kWheelSign = -1;

int32_t move(int32_t q, int16_t d, int32_t maxPx)
{
    const int32_t a = d < 0 ? -d : d;
    q += d * (a > kFastCounts ? kGainFastQ : kGainSlowQ);
    return clamp(q, 0, (maxPx - 1) * 4);
}

} // namespace

bool parseMouse(const uint8_t* d, uint16_t len, MouseLayout& out)
{
    out = MouseLayout{};
    uint16_t page = 0, rcount = 0;
    int32_t  lmin = 0;
    uint8_t  rsize = 0, rid = 0, depth = 0, mouseDepth = 0, nuse = 0;
    uint32_t usages[kMaxUsages] = {}, umin = 0;
    bool     range = false;
    uint16_t offs[16] = {};   // input bits so far, per report ID (low 4 bits)

    for (uint16_t i = 0; i < len;) {
        const uint8_t b = d[i];
        if (b == 0xFE) {                           // long item: skipped
            if (i + 2u >= len) break;
            i = (uint16_t)(i + 3u + d[i + 1]);
            continue;
        }
        const uint8_t n = (b & 3u) == 3u ? 4u : (b & 3u);
        if (i + 1u + n > len) break;
        uint32_t u = 0;
        for (uint8_t k = 0; k < n; k++) u |= (uint32_t)d[i + 1u + k] << (8u * k);
        int32_t v = (int32_t)u;
        if (n && n < 4u && ((u >> (8u * n - 1u)) & 1u)) v = (int32_t)(u | (~0u << (8u * n)));
        const uint8_t type = (b >> 2) & 3u, tag = b >> 4;
        i = (uint16_t)(i + 1u + n);

        if (type == 1) {                           // global
            if (tag == 0) page = (uint16_t)u;
            else if (tag == 1) lmin = v;
            else if (tag == 7) rsize = (uint8_t)u;
            else if (tag == 8) rid = (uint8_t)u;
            else if (tag == 9) rcount = (uint16_t)u;
        } else if (type == 2) {                    // local
            const uint32_t usage = n == 4 ? u : use(page, u);
            if (tag == 0 && nuse < kMaxUsages) usages[nuse++] = usage;
            else if (tag == 1) { umin = usage; range = true; }
        } else if (type == 0) {                    // main
            if (tag == 0xA) {                      // collection
                depth++;
                if (!mouseDepth && nuse && usages[0] == use(kPageDesktop, 0x02)) mouseDepth = depth;
            } else if (tag == 0xC) {               // end collection
                if (mouseDepth && depth == mouseDepth) {
                    if (out.x.size && out.y.size) return true;
                    mouseDepth = 0;
                }
                if (depth) depth--;
            } else if (tag == 8) {                 // input
                uint16_t& off = offs[rid & 15u];
                // Data (bit0 clear) and Variable (bit1 set) only: constants are padding.
                if (mouseDepth && !(u & 1u) && (u & 2u)) {
                    const uint16_t scan = rcount < kMaxScan ? rcount : kMaxScan;
                    for (uint16_t k = 0; k < scan; k++) {
                        const uint32_t usage = nuse ? usages[k < nuse ? k : nuse - 1u]
                                                    : (range ? umin + k : 0u);
                        const uint16_t at = (uint16_t)(off + k * rsize);
                        if (usage == use(kPageDesktop, 0x30)) { put(out.x, at, rsize, lmin); out.reportId = rid; }
                        else if (usage == use(kPageDesktop, 0x31)) put(out.y, at, rsize, lmin);
                        else if (usage == use(kPageDesktop, 0x38)) put(out.wheel, at, rsize, lmin);
                        else if (usage >= use(kPageButton, 1) && usage <= use(kPageButton, 3))
                            put(out.btn[(usage & 0xFFFFu) - 1u], at, rsize, lmin);
                    }
                }
                off = (uint16_t)(off + rsize * rcount);
            }
            nuse = 0;                              // locals end with every main item
            range = false;
        }
    }
    return out.x.size && out.y.size;
}

MouseLayout bootMouseLayout()
{
    MouseLayout l;
    for (uint8_t k = 0; k < 3; k++) l.btn[k] = Field{k, 1, false};
    l.x     = Field{8, 8, true};
    l.y     = Field{16, 8, true};
    l.wheel = Field{24, 8, true};   // a 4th byte, when the mouse sends one
    return l;
}

bool decodeMouse(const MouseLayout& l, const uint8_t* rep, uint16_t len, MouseReport& out)
{
    if (l.reportId) {
        if (!len || rep[0] != l.reportId) return false;
        rep++;
        len--;
    }
    if ((uint32_t)l.y.off + l.y.size > (uint32_t)len * 8u ||
        (uint32_t)l.x.off + l.x.size > (uint32_t)len * 8u) return false;
    out.dx      = (int16_t)clamp(field(l.x, rep, len), INT16_MIN, INT16_MAX);
    out.dy      = (int16_t)clamp(field(l.y, rep, len), INT16_MIN, INT16_MAX);
    out.wheel   = (int8_t)clamp(field(l.wheel, rep, len), INT8_MIN, INT8_MAX);
    out.buttons = 0;
    for (uint8_t k = 0; k < 3; k++) {
        if (field(l.btn[k], rep, len)) out.buttons |= (uint8_t)(1u << k);
    }
    return true;
}

uint16_t translateKey(uint8_t u, uint8_t mods, bool caps)
{
    static const char     kNum[]  = "1234567890";        // 0x1E..0x27
    static const char     kNumS[] = "!@#$%^&*()";
    static const char     kSym[]  = "-=[]\\\\;'`,./";    // 0x2D..0x38, 0x32 = the ISO key by Enter
    static const char     kSymS[] = "_+{}||:\"~<>?";
    static const char     kPad[]  = "/*-+\n1234567890.";  // keypad 0x54..0x63, as with Num Lock on
    static const char     kPl[]   = "acelnosxz";
    static const uint16_t kPlLo[] = {0x105, 0x107, 0x119, 0x142, 0x144, 0x0F3, 0x15B, 0x17A, 0x17C};

    const bool shift = (mods & kModShift) != 0;
    switch (u) {
    case 0x28: case 0x58: return kCodeEnter;
    case 0x2A: return kCodeBackspace;
    case 0x2B: return shift ? kCodePrev : kCodeNext;
    case 0x4A: return kCodeHome;
    case 0x4C: return kCodeDel;
    case 0x4D: return kCodeEnd;
    case 0x4F: return kCodeRight;
    case 0x50: return kCodeLeft;
    case 0x51: return kCodeDown;
    case 0x52: return kCodeUp;
    default: break;
    }
    if (mods & (kModCtrl | kModGui)) return 0;
    if (u >= 0x04 && u <= 0x1D) {
        const char c = (char)('a' + (u - 0x04));
        const bool upper = shift != caps;
        if (mods & kModAltGr) {
            for (uint8_t i = 0; kPl[i]; i++) {
                if (kPl[i] != c) continue;
                const uint16_t lo = kPlLo[i];
                return upper ? (lo == 0x0F3 ? 0x0D3 : (uint16_t)(lo - 1)) : lo;
            }
            return 0;
        }
        return (uint16_t)(upper ? c - ('a' - 'A') : c);
    }
    if (mods & kModAltGr) return 0;
    if (u == 0x2C) return ' ';
    if (u >= 0x1E && u <= 0x27) return (uint8_t)(shift ? kNumS : kNum)[u - 0x1E];
    if (u >= 0x2D && u <= 0x38) return (uint8_t)(shift ? kSymS : kSym)[u - 0x2D];
    if (u >= 0x54 && u <= 0x63) return (uint8_t)kPad[u - 0x54];
    return 0;
}

int8_t keyPad(uint8_t u)
{
    static const uint8_t kBlock[16] = {
        0x1D, 0x1B, 0x06, 0x19,   // Z X C V
        0x04, 0x16, 0x07, 0x09,   // A S D F
        0x14, 0x1A, 0x08, 0x15,   // Q W E R
        0x1E, 0x1F, 0x20, 0x21,   // 1 2 3 4
    };
    for (uint8_t i = 0; i < 16; i++) if (kBlock[i] == u) return (int8_t)i;
    return -1;
}

// ── Mouse ──

void HidHostInput::sendMouse(uint32_t nowMs)
{
    const uint16_t x = (uint16_t)(xq_ >> 2), y = (uint16_t)(yq_ >> 2);
    const int8_t steps = (int8_t)clamp(mSteps_, -63, 63);
    mSteps_ = (int16_t)(mSteps_ - steps);
    const uint8_t frame[10] = {
        CROSSPAD_SYSEX_START, CROSSPAD_SYSEX_MANUFACTURER, CROSSPAD_CMD_MOUSE,
        (uint8_t)((mAttached_ ? 1u : 0u) | ((mButtons_ & 1u) ? 2u : 0u) | ((mButtons_ & 4u) ? 4u : 0u)),
        (uint8_t)((x >> 7) & 0x7F), (uint8_t)(x & 0x7F),
        (uint8_t)((y >> 7) & 0x7F), (uint8_t)(y & 0x7F),
        (uint8_t)((uint8_t)steps & 0x7F),
        CROSSPAD_SYSEX_END,
    };
    sink_(frame, sizeof frame, ctx_);
    mTx_ = nowMs;
    mDirty_ = mSteps_ != 0;
}

void HidHostInput::mouseDetach()
{
    if (!mAttached_) return;
    mAttached_ = false;
    mButtons_ = 0;
    sendMouse(mTx_);
}

void HidHostInput::mouseReport(const MouseLayout& l, const uint8_t* rep, uint16_t len, uint32_t nowMs)
{
    MouseReport r;
    if (!decodeMouse(l, rep, len, r)) return;
    if (!mAttached_) {
        // A mouse is there once it says something: a keyboard's own mouse
        // interface (macro keys) that never reports shows no cursor.
        mAttached_ = true;
        mButtons_ = 0;
        mSteps_ = 0;
        xq_ = (kScreenW / 2) * 4;
        yq_ = (kScreenH / 2) * 4;
    }
    const uint8_t pressed = (uint8_t)(r.buttons & ~mButtons_);
    if (pressed & 2u) { rmb_ = nowMs; rmbEver_ = true; }
    const bool now = ((r.buttons ^ mButtons_) & 5u) || r.wheel;   // a left or middle edge and the wheel go at once
    mButtons_ = r.buttons;
    if (r.dx || r.dy) {
        xq_ = move(xq_, r.dx, kScreenW);
        yq_ = move(yq_, r.dy, kScreenH);
    }
    mSteps_ = (int16_t)(mSteps_ + kWheelSign * r.wheel);
    mDirty_ = true;
    if (now) sendMouse(nowMs);
}

// ── Keyboard ──

void HidHostInput::sendKey(uint16_t code)
{
    const uint8_t frame[6] = {
        CROSSPAD_SYSEX_START, CROSSPAD_SYSEX_MANUFACTURER, CROSSPAD_CMD_KEY,
        (uint8_t)((code >> 7) & 0x7F), (uint8_t)(code & 0x7F), CROSSPAD_SYSEX_END,
    };
    sink_(frame, sizeof frame, ctx_);
}

void HidHostInput::sendPad(uint8_t usage, bool down)
{
    const int8_t pad = keyPad(usage);
    if (pad < 0) return;
    const uint8_t frame[6] = {
        CROSSPAD_SYSEX_START, CROSSPAD_SYSEX_MANUFACTURER, CROSSPAD_CMD_KEY_PAD,
        (uint8_t)pad, (uint8_t)(down ? 1 : 0), CROSSPAD_SYSEX_END,
    };
    sink_(frame, sizeof frame, ctx_);
}

static bool held(const uint8_t* keys, uint8_t u)
{
    for (uint8_t i = 0; i < 6; i++) if (keys[i] == u) return true;
    return false;
}

void HidHostInput::keyboardAttach(uint32_t)
{
    kAttached_ = true;
    caps_ = esc_ = escEver_ = false;
    mods_ = repUsage_ = 0;
    std::memset(keys_, 0, sizeof keys_);
}

void HidHostInput::keyboardDetach()
{
    for (uint8_t i = 0; i < 6; i++) if (keys_[i] >= 0x04) sendPad(keys_[i], false);
    std::memset(keys_, 0, sizeof keys_);
    kAttached_ = esc_ = false;
    repUsage_ = 0;
}

void HidHostInput::keyboardReport(const uint8_t* rep, uint16_t len, uint32_t nowMs)
{
    // Usage 0x01 in the key slots: more keys down than the report holds.
    if (!kAttached_ || len < 8 || rep[2] == 0x01) return;
    const uint8_t* keys = rep + 2;
    mods_ = rep[0];
    for (uint8_t i = 0; i < 6; i++)
        if (keys_[i] >= 0x04 && !held(keys, keys_[i])) sendPad(keys_[i], false);
    for (uint8_t i = 0; i < 6; i++) {
        const uint8_t u = keys[i];
        if (u < 0x04 || held(keys_, u)) continue;
        sendPad(u, true);
        if (u == kKeyEsc) { escT_ = nowMs; escEver_ = true; continue; }
        if (u == kKeyCaps) { caps_ = !caps_; continue; }
        const uint16_t c = translateKey(u, mods_, caps_);
        if (!c) continue;
        sendKey(c);
        // Enter presses the encoder outside a text field: a held one is one press.
        repUsage_ = c == kCodeEnter ? 0 : u;
        repT_ = nowMs + kRepeatDelayMs;
    }
    esc_ = held(keys, kKeyEsc);
    if (repUsage_ && !held(keys, repUsage_)) repUsage_ = 0;
    std::memcpy(keys_, keys, sizeof keys_);
}

// ── Both ──

void HidHostInput::loop(uint32_t nowMs)
{
    if (mAttached_) {
        const uint32_t since = nowMs - mTx_;
        if ((mDirty_ && since >= kMouseTxMinMs) || since >= kHeartbeatMs) sendMouse(nowMs);
    }
    if (repUsage_ && (int32_t)(nowMs - repT_) >= 0) {
        repT_ += kRepeatMs;
        const uint16_t c = translateKey(repUsage_, mods_, caps_);
        if (c) sendKey(c);
    }
}

bool HidHostInput::backHeld(uint32_t nowMs) const
{
    const bool rmb = mAttached_ && ((mButtons_ & 2u) || (rmbEver_ && nowMs - rmb_ < kBackMinMs));
    const bool esc = kAttached_ && (esc_ || (escEver_ && nowMs - escT_ < kBackMinMs));
    return rmb || esc;
}

} // namespace crosspad::hid
