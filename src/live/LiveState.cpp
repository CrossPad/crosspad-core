// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/live/LiveState.hpp"
#include "Wire.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace crosspad::live {
namespace {

constexpr uint8_t kVersion = 1;

/// Writes within kMaxPayload; what would not fit is left out.
class Writer {
public:
    explicit Writer(uint8_t* out) : out_(out) { u8(kVersion); }
    void u8(uint8_t v) { if (n_ < kMaxPayload) out_[n_++] = v; }
    void flag(bool v) { u8(v ? 1 : 0); }
    void u16(uint16_t v) { u8((uint8_t)v); u8((uint8_t)(v >> 8)); }
    void u32(uint32_t v) { u16((uint16_t)v); u16((uint16_t)(v >> 16)); }
    void f32(float v) { uint32_t b; std::memcpy(&b, &v, 4); u32(b); }
    void text(const std::string& s, size_t max)
    {
        const std::string t = clipped(s, max);
        u8((uint8_t)t.size());
        for (char c : t) u8((uint8_t)c);
    }
    size_t size() const { return n_; }

private:
    uint8_t* out_;
    size_t n_ = 0;
};

/// Reads what is there; ok() turns false at the first field that is not.
class Reader {
public:
    Reader(const uint8_t* d, size_t n) : d_(d), n_(n) { if (u8() < 1) ok_ = false; }
    uint8_t u8()
    {
        if (at_ >= n_) { ok_ = false; return 0; }
        return d_[at_++];
    }
    /// A number that must be under @p end.
    uint8_t below(uint8_t end) { const uint8_t v = u8(); if (v >= end) ok_ = false; return v; }
    bool flag() { return below(2) != 0; }
    uint16_t u16() { const uint16_t lo = u8(); return (uint16_t)(lo | (u8() << 8)); }
    uint32_t u32() { const uint32_t lo = u16(); return lo | ((uint32_t)u16() << 16); }
    float f32(float min, float max)
    {
        const uint32_t b = u32();
        float v;
        std::memcpy(&v, &b, 4);
        if (!std::isfinite(v) || v < min || v > max) { ok_ = false; return 0.0f; }
        return v;
    }
    /// Text for a screen or a path: no control characters, and always UTF-8.
    std::string text(size_t max)
    {
        const size_t len = u8();
        if (len > max || at_ + len > n_) { ok_ = false; return {}; }
        std::string s(reinterpret_cast<const char*>(d_ + at_), len);
        at_ += len;
        for (char c : s) if ((uint8_t)c < 0x20 || c == 0x7F) ok_ = false;
        // A name on the card may be in any code page: what is not UTF-8 reads as '?'.
        for (size_t i = 0; i < s.size();) {
            const size_t len8 = utf8Length(s, i);
            if (!len8) s[i] = '?';
            i += len8 ? len8 : 1;
        }
        return s;
    }
    /// A path below the card's root: never up and out of it.
    std::string path(size_t max)
    {
        std::string s = text(max);
        for (size_t at = 0; at <= s.size();) {
            const size_t e = std::min(s.find('/', at), s.size());
            if (s.compare(at, e - at, "..") == 0) ok_ = false;
            at = e + 1;
        }
        if (s.find('\\') != std::string::npos) ok_ = false;
        return s;
    }
    bool ok() const { return ok_; }

private:
    const uint8_t* d_;
    size_t n_, at_ = 0;
    bool ok_ = true;
};

constexpr float kMaxBars = 1.0e6f;
constexpr float kMaxBpm = 1000.0f;

template <class T> bool done(const Reader& r, T& v, T& out)
{
    if (!r.ok()) return false;
    out = std::move(v);
    return true;
}

} // namespace

std::string clipped(const std::string& text, size_t max)
{
    if (text.size() <= max) return text;
    size_t n = max;
    while (n > 0 && ((uint8_t)text[n] & 0xC0) == 0x80) --n;
    return text.substr(0, n);
}

// ── Transport ───────────────────────────────────────────────────────────────

size_t encode(const Transport& s, uint8_t* out)
{
    Writer w(out);
    w.u8(s.seqMode); w.u8(s.seqState); w.u8(s.scene); w.u8(s.pendingScene); w.u8(s.sceneBars); w.u8(s.countInLeft);
    w.flag(s.songMode); w.u8(s.songPos); w.u8(s.songPass); w.flag(s.click); w.f32(s.bpm); w.f32(s.progress);
    w.flag(s.playing); w.u8(s.songCountIn); w.u8(s.take); w.flag(s.punchable); w.f32(s.songBpm);
    /* Bars and a fraction apart: a float alone is a hundredth of a beat out by bar 1000. */
    const double bars = s.bars > 0.0 ? s.bars : 0.0;
    const uint32_t whole = (uint32_t)bars;
    w.u32(whole); w.f32((float)(bars - whole));
    w.u32(s.loopFrom); w.u32(s.loopTo);
    w.u8(s.seqsMode); w.u8((uint8_t)s.slot); w.u8((uint8_t)s.queued); w.u16((uint16_t)s.entry); w.u8(s.pass);
    w.f32(s.frac); w.f32(s.seqBars); w.f32(s.songBars);
    return w.size();
}
bool decode(const uint8_t* d, size_t n, Transport& out)
{
    Reader r(d, n);
    Transport s;
    s.seqMode = r.below(5); s.seqState = r.below(5); s.scene = r.u8(); s.pendingScene = r.u8(); s.sceneBars = r.u8();
    s.countInLeft = r.u8(); s.songMode = r.flag(); s.songPos = r.u8(); s.songPass = r.u8(); s.click = r.flag();
    s.bpm = r.f32(0.0f, kMaxBpm); s.progress = r.f32(0.0f, 1.0f);
    s.playing = r.flag(); s.songCountIn = r.u8(); s.take = r.below(3); s.punchable = r.flag();
    s.songBpm = r.f32(0.0f, kMaxBpm);
    const uint32_t whole = r.u32();
    s.bars = (double)whole + r.f32(0.0f, 1.0f);
    if (whole > (uint32_t)kMaxBars) return false;
    s.loopFrom = r.u32(); s.loopTo = r.u32();
    s.seqsMode = r.below(3); s.slot = (int8_t)r.u8(); s.queued = (int8_t)r.u8(); s.entry = (int16_t)r.u16(); s.pass = r.u8();
    s.frac = r.f32(0.0f, 1.0f); s.seqBars = r.f32(0.0f, kMaxBars); s.songBars = r.f32(0.0f, kMaxBars);
    return done(r, s, out);
}

// ── Song, Kit ───────────────────────────────────────────────────────────────

size_t encode(const Song& s, uint8_t* out)
{
    Writer w(out);
    w.text(s.name, kMaxText); w.u8(s.openState); w.u32(s.revision);
    return w.size();
}
bool decode(const uint8_t* d, size_t n, Song& out)
{
    Reader r(d, n);
    Song s;
    s.name = r.path(kMaxText); s.openState = r.below(4); s.revision = r.u32();
    if (!s.name.empty() && s.name[0] == '/') return false;
    return done(r, s, out);
}

size_t encode(const Kit& s, uint8_t* out)
{
    Writer w(out);
    w.text(s.path, 2 * kMaxText); w.flag(s.loading); w.u8(s.progress); w.text(s.name, 40); w.flag(s.edited);
    return w.size();
}
bool decode(const uint8_t* d, size_t n, Kit& out)
{
    Reader r(d, n);
    Kit s;
    s.path = r.path(2 * kMaxText); s.loading = r.flag(); s.progress = r.below(101); s.name = r.text(40); s.edited = r.flag();
    return done(r, s, out);
}

// ── Work ────────────────────────────────────────────────────────────────────

size_t encode(const Work& s, uint8_t* out)
{
    Writer w(out);
    w.u8(s.bounce); w.u8(s.bouncePct); w.u16(s.pieces); w.u16(s.piecesDone);
    for (uint8_t f : s.freeze) w.u8(f);
    w.u8(s.edit); w.u8(s.editPct); w.u8(s.tool); w.u8(s.toolPct);
    w.flag(s.recording); w.flag(s.recWaiting); w.flag(s.recWithSong); w.u32(s.recFrames); w.u32(s.recRate); w.u32(s.recFromBar);
    w.flag(s.previewing); w.u32(s.previewFrame);
    w.text(s.subject, kMaxText); w.text(s.result, 80);
    return w.size();
}
bool decode(const uint8_t* d, size_t n, Work& out)
{
    Reader r(d, n);
    Work s;
    s.bounce = r.below(4); s.bouncePct = r.below(101); s.pieces = r.u16(); s.piecesDone = r.u16();
    for (uint8_t& f : s.freeze) f = r.below(4);
    s.edit = r.below(4); s.editPct = r.below(101); s.tool = r.below(4); s.toolPct = r.below(101);
    s.recording = r.flag(); s.recWaiting = r.flag(); s.recWithSong = r.flag();
    s.recFrames = r.u32(); s.recRate = r.u32(); s.recFromBar = r.u32();
    s.previewing = r.flag(); s.previewFrame = r.u32();
    s.subject = r.path(kMaxText); s.result = r.text(80);
    return done(r, s, out);
}

// ── Leds, Meters, Device ────────────────────────────────────────────────────

size_t encode(const Leds& s, uint8_t* out)
{
    Writer w(out);
    for (const auto& led : s.rgb) for (uint8_t c : led) w.u8(c);
    return w.size();
}
bool decode(const uint8_t* d, size_t n, Leds& out)
{
    Reader r(d, n);
    Leds s;
    for (auto& led : s.rgb) for (uint8_t& c : led) c = r.u8();
    return done(r, s, out);
}

size_t encode(const Meters& s, uint8_t* out)
{
    Writer w(out);
    w.u8(s.voices); w.u8(s.streaming); w.u8(s.limit); w.flag(s.full); w.flag(s.unlimited); w.u8(s.renderPct); w.u32(s.overruns);
    w.u16((uint16_t)s.levelL); w.u16((uint16_t)s.levelR);
    w.u8(s.fps); w.u8(s.cpu0); w.u8(s.cpu1); w.u8(s.dspPct);
    w.u32(s.sramFreeKb); w.u32(s.sramMinKb); w.u32(s.psramFreeKb); w.u32(s.psramBlockKb);
    return w.size();
}
bool decode(const uint8_t* d, size_t n, Meters& out)
{
    Reader r(d, n);
    Meters s;
    s.voices = r.u8(); s.streaming = r.u8(); s.limit = r.u8(); s.full = r.flag(); s.unlimited = r.flag(); s.renderPct = r.u8(); s.overruns = r.u32();
    s.levelL = (int16_t)r.u16(); s.levelR = (int16_t)r.u16();
    s.fps = r.u8(); s.cpu0 = r.u8(); s.cpu1 = r.u8(); s.dspPct = r.u8();
    s.sramFreeKb = r.u32(); s.sramMinKb = r.u32(); s.psramFreeKb = r.u32(); s.psramBlockKb = r.u32();
    return done(r, s, out);
}

size_t encode(const Device& s, uint8_t* out)
{
    Writer w(out);
    w.text(s.kit, 24); w.text(s.version, 32); w.text(s.app, 32); w.text(s.core, 24); w.text(s.gui, 24);
    w.flag(s.topBar); w.u8(s.usb); w.flag(s.card); w.u32(s.cardId);
    return w.size();
}
bool decode(const uint8_t* d, size_t n, Device& out)
{
    Reader r(d, n);
    Device s;
    s.kit = r.text(24); s.version = r.text(32); s.app = r.text(32); s.core = r.text(24); s.gui = r.text(24);
    s.topBar = r.flag(); s.usb = r.below(3); s.card = r.flag(); s.cardId = r.u32();
    return done(r, s, out);
}

// ── Apps ────────────────────────────────────────────────────────────────────

bool Apps::add(const char* name)
{
    if (!name || !*name || std::strchr(name, ',')) return true;
    const size_t len = std::strlen(name);
    if (names.size() + (names.empty() ? 0 : 1) + len > kMost) return false;
    if (!names.empty()) names += ',';
    names += name;
    return true;
}

bool Apps::has(const char* name) const
{
    if (!name || !*name || std::strchr(name, ',')) return false;
    const size_t len = std::strlen(name);
    for (size_t at = 0; at < names.size();) {
        const size_t end = std::min(names.find(',', at), names.size());
        if (end - at == len && names.compare(at, len, name) == 0) return true;
        at = end + 1;
    }
    return false;
}

size_t encode(const Apps& s, uint8_t* out)
{
    static_assert(1 + Apps::kMost <= kMaxPayload, "the names do not fit");
    Writer w(out);
    w.text(s.names, Apps::kMost);
    return w.size();
}
bool decode(const uint8_t* d, size_t n, Apps& out)
{
    Reader r(d, n);
    Apps s;
    s.names = r.text(Apps::kMost);
    return done(r, s, out);
}

// ── Place ───────────────────────────────────────────────────────────────────

bool Place::operator==(const Place& o) const
{
    return app == o.app && under == o.under && bar == o.bar && size == o.size && !std::memcmp(bytes, o.bytes, size);
}

size_t encode(const Place& s, uint8_t* out)
{
    static_assert(1 + 32 + 32 + 1 + 1 + Place::kMaxBytes <= kMaxPayload, "an app's place does not fit");
    Writer w(out);
    w.text(s.app, 31); w.text(s.under, 31); w.u8(s.bar);
    w.u8(s.size);
    for (uint8_t i = 0; i < s.size; ++i) w.u8(s.bytes[i]);
    return w.size();
}
bool decode(const uint8_t* d, size_t n, Place& out)
{
    Reader r(d, n);
    Place s;
    s.app = r.text(31); s.under = r.text(31); s.bar = r.u8();
    s.size = r.below(Place::kMaxBytes + 1);
    if (!r.ok()) return false;
    for (uint8_t i = 0; i < s.size; ++i) s.bytes[i] = r.u8();
    return done(r, s, out);
}

// ── Sockets ─────────────────────────────────────────────────────────────────

size_t encode(const Sockets& s, uint8_t* out)
{
    using K = Sockets;
    Writer w(out);
    w.u8(s.outputs);
    for (size_t i = 0; i < s.outputs && i < K::kOutputs; ++i) {
        const auto& o = s.out[i];
        w.text(o.name, K::kName); w.text(o.bus, K::kName); w.u8(o.level); w.flag(o.muted);
    }
    w.u8(s.inputs); w.f32(s.stepDb); w.f32(s.maxDb);
    for (size_t i = 0; i < s.inputs && i < K::kInputs; ++i) {
        const auto& in = s.in[i];
        w.text(in.channel, K::kName); w.u8((uint8_t)in.gain); w.u8((uint8_t)in.min); w.u8((uint8_t)in.max);
        w.flag(in.connected); w.u8(in.source); w.u8(in.sources);
        for (size_t k = 0; k < in.sources && k < K::kSources; ++k) w.text(in.sourceName[k], K::kName);
    }
    w.u8(s.pairs); w.u8(s.pair);
    for (size_t i = 0; i < s.pairs && i < K::kPairs; ++i) w.text(s.pairName[i], K::kName);
    for (const auto& c : s.onCodec) w.text(c, K::kName);
    return w.size();
}
bool decode(const uint8_t* d, size_t n, Sockets& out)
{
    using K = Sockets;
    Reader r(d, n);
    K s;
    s.outputs = r.below(K::kOutputs + 1);
    for (size_t i = 0; r.ok() && i < s.outputs; ++i) {
        auto& o = s.out[i];
        o.name = r.text(K::kName); o.bus = r.text(K::kName); o.level = r.below(101); o.muted = r.flag();
    }
    s.inputs = r.below(K::kInputs + 1); s.stepDb = r.f32(0.01f, 48.0f); s.maxDb = r.f32(-200.0f, 200.0f);
    for (size_t i = 0; r.ok() && i < s.inputs; ++i) {
        auto& in = s.in[i];
        in.channel = r.text(K::kName); in.gain = (int8_t)r.u8(); in.min = (int8_t)r.u8(); in.max = (int8_t)r.u8();
        in.connected = r.flag(); in.source = r.below(K::kSources); in.sources = r.below(K::kSources + 1);
        for (size_t k = 0; r.ok() && k < in.sources; ++k) in.sourceName[k] = r.text(K::kName);
    }
    s.pairs = r.below(K::kPairs + 1); s.pair = r.below(K::kPairs);
    for (size_t i = 0; r.ok() && i < s.pairs; ++i) s.pairName[i] = r.text(K::kName);
    for (auto& c : s.onCodec) c = r.text(K::kName);
    return done(r, s, out);
}

// ── Frames ──────────────────────────────────────────────────────────────────

size_t frame(uint8_t* out, Section section, unsigned seq, uint32_t tick, const uint8_t* payload, size_t n)
{
    if (n > kMaxPayload) n = kMaxPayload;
    out[0] = 0xF0; out[1] = 0x7D; out[2] = 0x1F; out[3] = kStateSub;
    out[4] = (uint8_t)section;
    put7(out + 5, seq % kSeqSpan, 2);
    put7(out + 7, tick & 0x0FFFFFFF, 4);
    size_t at = kHead;
    at += pack7(out + at, payload, n);
    out[at++] = 0xF7;
    return at;
}

bool parse(const uint8_t* d, size_t n, Parsed& out)
{
    if (n < kHead + 2 || n > kMaxFrame || d[0] != 0xF0 || d[1] != 0x7D || d[2] != 0x1F || d[3] != kStateSub || d[n - 1] != 0xF7)
        return false;
    for (size_t i = 4; i + 1 < n; ++i) if (d[i] & 0x80) return false;
    if (d[4] < 1) return false;
    out.section = (Section)d[4];
    out.seq = ((unsigned)d[5] << 7) | d[6];
    out.tick = ((uint32_t)d[7] << 21) | ((uint32_t)d[8] << 14) | ((uint32_t)d[9] << 7) | d[10];
    return unpack7(d + kHead, n - kHead - 1, out.payload, kMaxPayload, out.size);
}

} // namespace crosspad::live
