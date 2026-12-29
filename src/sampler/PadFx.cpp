// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/sampler/PadFx.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace crosspad {

using fxdsp::clampf;
using fxdsp::softClip;

// ── What the kit says ────────────────────────────────────────────────────────

namespace {

struct Names { const char* json; const char* label; const char* corner; };
constexpr Names kNames[] = {
    {"", "", ""},
    {"lowpass", "LOW PASS", "LP"},
    {"highpass", "HIGH PASS", "HP"},
    {"delay", "DELAY", "DLY"},
    {"tapestop", "TAPE STOP", "STOP"},
};
constexpr uint8_t kTypes = sizeof(kNames) / sizeof(kNames[0]);

const Names& names(PadFxType t)
{
    const auto i = static_cast<uint8_t>(t);
    return kNames[i < kTypes ? i : 0];
}

template <typename T>
T within(T v, int lo, int hi)
{
    return static_cast<T>(v < lo ? lo : (v > hi ? hi : v));
}

} // namespace

const char* padFxName(PadFxType t)  { return names(t).json; }
const char* padFxLabel(PadFxType t) { return names(t).label; }
const char* padFxShort(PadFxType t) { return names(t).corner; }

PadFxType padFxFromName(const char* name)
{
    for (uint8_t i = 1; name && i < kTypes; ++i) {
        if (std::strcmp(name, kNames[i].json) == 0) return static_cast<PadFxType>(i);
    }
    return PadFxType::None;
}

PadFx PadFx::defaults(PadFxType type)
{
    PadFx f;
    f.type = type;
    switch (type) {
        case PadFxType::LowPass:  f.toggle = true; f.hz = 500; f.ms = 400; break;
        case PadFxType::HighPass: f.toggle = true; f.hz = 400; f.ms = 250; break;
        case PadFxType::Delay:    f.ms = 375; f.feedback = 85; f.wet = 70; break;
        case PadFxType::TapeStop: f.ms = 900; break;
        default: break;
    }
    return f;
}

void PadFx::clamp()
{
    switch (type) {
        case PadFxType::LowPass:
        case PadFxType::HighPass:
            hz = within(hz, 40, 12000);
            ms = within(ms, 20, 5000);
            break;
        case PadFxType::Delay:
            ms = within(ms, 40, static_cast<int>(PadFxChain::kMaxDelaySec * 1000.0f));
            feedback = within(feedback, 0, 95);
            wet = within(wet, 0, 100);
            break;
        case PadFxType::TapeStop:
            ms = within(ms, 100, static_cast<int>(PadFxChain::kMaxTapeSec * 1000.0f));
            break;
        default: break;
    }
}

// ── Which are on ─────────────────────────────────────────────────────────────

bool PadFxState::press(uint8_t pad, const PadFx& fx)
{
    if (pad >= kPads || !fx.any()) return false;
    const auto b = static_cast<uint16_t>(1u << pad);
    type_[pad].store(fx.type, std::memory_order_relaxed);
    if (fx.toggle) {
        held_.fetch_and(static_cast<uint16_t>(~b), std::memory_order_acq_rel);
        return !(on_.fetch_xor(b, std::memory_order_acq_rel) & b);
    }
    held_.fetch_or(b, std::memory_order_acq_rel);
    on_.fetch_or(b, std::memory_order_acq_rel);
    return true;
}

bool PadFxState::release(uint8_t pad)
{
    if (pad >= kPads) return false;
    const auto b = static_cast<uint16_t>(1u << pad);
    if (!(held_.fetch_and(static_cast<uint16_t>(~b), std::memory_order_acq_rel) & b)) return false;
    return on_.fetch_and(static_cast<uint16_t>(~b), std::memory_order_acq_rel) & b;
}

uint16_t PadFxState::clear()
{
    held_.store(0, std::memory_order_release);
    return on_.exchange(0, std::memory_order_acq_rel);
}

bool PadFxState::typeOn(PadFxType type) const
{
    const uint16_t on = on_.load(std::memory_order_acquire);
    for (uint8_t p = 0; p < kPads; ++p) {
        if ((on >> p) & 1u && type_[p].load(std::memory_order_relaxed) == type) return true;
    }
    return false;
}

// ── The sound ────────────────────────────────────────────────────────────────

namespace {
constexpr float kOpenLowHz   = 18000.0f;   // a low pass that is not there
constexpr float kOpenHighHz  = 20.0f;      // a high pass that is not there
constexpr float kFilterRes   = 0.35f;      // Q 0.77: no peak to speak of
constexpr float kFilterIn    = 8.0f;       // the filter takes over in the first 1/8 of its glide
constexpr float kLoopToneHz  = 5000.0f;    // each echo a little darker than the last
constexpr float kTailFeedback = 0.45f;     // let go: the echoes die away
constexpr float kSendSec     = 0.005f;
constexpr float kNothing     = 1.0e-4f;    // -80 dBFS: the tail is over
constexpr float kTapeBackSec = 0.015f;
constexpr float kKillSec     = 0.005f;
}

uint32_t PadFxChain::floatsFor(uint32_t rate)
{
    const float sec = kMaxDelaySec + kMaxTapeSec;
    return 2u * (static_cast<uint32_t>(sec * static_cast<float>(rate)) + 8u);
}

void PadFxChain::attach(float* mem, uint32_t floats)
{
    memFloats_ = floats;
    memGen_.fetch_add(1, std::memory_order_relaxed);
    mem_.store(mem, std::memory_order_seq_cst);
}

float* PadFxChain::detach() { return mem_.exchange(nullptr, std::memory_order_seq_cst); }

void PadFxChain::set(const PadFx& asked, bool on)
{
    PadFx fx = asked;
    fx.clamp();
    if (!fx.any()) return;
    if (on) {
        switch (fx.type) {
            case PadFxType::LowPass:  lpHz_.store(fx.hz); lpMs_.store(fx.ms); break;
            case PadFxType::HighPass: hpHz_.store(fx.hz); hpMs_.store(fx.ms); break;
            case PadFxType::Delay:
                dlyMs_.store(fx.ms);
                dlyFeedback_.store(fx.feedback);
                dlyWet_.store(fx.wet);
                break;
            case PadFxType::TapeStop: tapeMs_.store(fx.ms); break;
            default: break;
        }
        want_.fetch_or(bit(fx.type), std::memory_order_acq_rel);
    } else {
        want_.fetch_and(static_cast<uint8_t>(~bit(fx.type)), std::memory_order_acq_rel);
    }
}

void PadFxChain::kill()
{
    want_.store(0, std::memory_order_release);
    kill_.store(true, std::memory_order_release);
}

void PadFxChain::forget()
{
    low_ = Filter{};
    high_ = Filter{};
    echo_ = Echo{};
    tape_ = Tape{};
}

void PadFxChain::process(float* io, uint32_t frames)
{
    inUse_.store(true, std::memory_order_seq_cst);
    float* const mem = mem_.load(std::memory_order_seq_cst);
    const float rate = rate_.load(std::memory_order_relaxed);
    /* An echo or a tape lives in the memory it began in, at places counted at
     * the rate it began with: over other memory it would play what is not its
     * own, at another rate run past the end. */
    const uint32_t gen = memGen_.load(std::memory_order_relaxed);   // published by mem_
    if (!mem || gen != genSeen_) { echo_ = Echo{}; tape_ = Tape{}; }
    if (rate != rateSeen_) forget();
    genSeen_ = gen;
    rateSeen_ = rate;

    if (kill_.exchange(false, std::memory_order_acq_rel) && !killing_) {
        killing_ = true;
        out_ = 1.0f;
    }

    for (uint32_t done = 0; done < frames;) {
        const uint32_t n = std::min(kChunk, frames - done);
        float* const b = io + 2 * done;
        // What is switched on while a kill fades out starts after it, clean.
        const uint8_t want = killing_ ? 0 : want_.load(std::memory_order_acquire);
        float plain[2 * kChunk];
        if (killing_) std::memcpy(plain, b, 2 * n * sizeof(float));

        low_.render(b, n, want & bit(PadFxType::LowPass), false,
                    lpHz_.load(std::memory_order_relaxed), lpMs_.load(std::memory_order_relaxed), rate);
        high_.render(b, n, want & bit(PadFxType::HighPass), true,
                     hpHz_.load(std::memory_order_relaxed), hpMs_.load(std::memory_order_relaxed), rate);
        if (mem) {
            echo(b, n, want & bit(PadFxType::Delay), mem, rate);
            tape(b, n, want & bit(PadFxType::TapeStop), mem, rate);
        }

        if (killing_) {
            const float step = 1.0f / (kKillSec * rate);
            for (uint32_t i = 0; i < n; ++i) {
                out_ = std::max(0.0f, out_ - step);
                for (int ch = 0; ch < 2; ++ch) {
                    b[2 * i + ch] = plain[2 * i + ch] + (b[2 * i + ch] - plain[2 * i + ch]) * out_;
                }
            }
            if (out_ <= 0.0f) { killing_ = false; forget(); }
        }
        done += n;
    }
    running_.store(killing_ || low_.run || high_.run || echo_.run || tape_.run, std::memory_order_release);
    inUse_.store(false, std::memory_order_seq_cst);
}

void PadFxChain::Filter::render(float* io, uint32_t n, bool on, bool high, float hz, float ms, float rate)
{
    if (!run) {
        if (!on) return;
        run = true;
        pos = wet = 0.0f;
        svf[0].reset();
        svf[1].reset();
    }
    const float goal = on ? 1.0f : 0.0f;
    const float step = static_cast<float>(n) * 1000.0f / (ms * rate);
    pos = pos < goal ? std::min(goal, pos + step) : std::max(goal, pos - step);

    // Even steps in pitch, not in Hz: that is what a glide sounds like.
    const float open = high ? kOpenHighHz : kOpenLowHz;
    svf[0].set(open * std::pow(hz / open, pos), kFilterRes, rate);
    svf[1].a1 = svf[0].a1; svf[1].a2 = svf[0].a2; svf[1].a3 = svf[0].a3; svf[1].k = svf[0].k;

    const float wetTo = std::min(1.0f, pos * kFilterIn);
    const float dw = (wetTo - wet) / static_cast<float>(n);
    for (uint32_t i = 0; i < n; ++i) {
        wet += dw;
        for (int ch = 0; ch < 2; ++ch) {
            float lo, band, hi;
            const float x = io[2 * i + ch];
            svf[ch].tick(x, lo, band, hi);
            io[2 * i + ch] = x + ((high ? hi : lo) - x) * wet;
        }
    }
    wet = wetTo;
    if (!on && pos <= 0.0f) run = false;
}

void PadFxChain::echo(float* io, uint32_t n, bool on, float* mem, float rate)
{
    Echo& e = echo_;
    if (!e.run) {
        if (!on) return;
        // The time is taken here: moved under a running echo it would jump.
        const auto room = static_cast<uint32_t>(kMaxDelaySec * rate);
        const uint32_t len = static_cast<uint32_t>(dlyMs_.load(std::memory_order_relaxed) * 0.001f * rate);
        e = Echo{};
        e.len = std::max<uint32_t>(1, std::min({len, room, memFloats_ / 2}));
        e.tone[0].setHz(kLoopToneHz, rate);
        e.tone[1].a = e.tone[0].a;
        e.feedback = kTailFeedback;
        e.wet = dlyWet_.load(std::memory_order_relaxed) * 0.01f;
        e.run = true;
    }
    const float step = 1.0f / (kSendSec * rate);
    const float sendTo = on ? 1.0f : 0.0f;
    const float fbTo = on ? dlyFeedback_.load(std::memory_order_relaxed) * 0.01f : kTailFeedback;
    for (uint32_t i = 0; i < n; ++i) {
        e.send = e.send < sendTo ? std::min(sendTo, e.send + step) : std::max(sendTo, e.send - step);
        e.feedback = e.feedback < fbTo ? std::min(fbTo, e.feedback + step) : std::max(fbTo, e.feedback - step);
        float* const cell = mem + 2 * e.pos;
        const bool there = e.age >= e.len;   // else what is in the memory is not ours yet
        float loud = 0.0f;
        for (int ch = 0; ch < 2; ++ch) {
            const float back = there ? cell[ch] : 0.0f;
            // The clip is in the loop: whatever goes in, it stays within +-1.
            cell[ch] = softClip(io[2 * i + ch] * e.send + e.tone[ch].lp(back) * e.feedback);
            loud = std::max(loud, std::fabs(cell[ch]));
            io[2 * i + ch] += back * e.wet;
        }
        if (++e.pos == e.len) e.pos = 0;
        if (e.age < e.len) ++e.age;
        e.quiet = loud > kNothing ? 0 : e.quiet + 1;
    }
    // Once round the loop with nothing in it.
    if (!on && e.send <= 0.0f && e.quiet > e.len) e.run = false;
}

void PadFxChain::tape(float* io, uint32_t n, bool on, float* mem, float rate)
{
    Tape& t = tape_;
    const uint32_t from = 2u * static_cast<uint32_t>(kMaxDelaySec * rate);   // after the echo's part
    if (!t.run) {
        if (!on || memFloats_ < from + 64) return;
        t = Tape{};
        t.total = std::max<uint32_t>(16, std::min<uint32_t>(tapeMs_.load(std::memory_order_relaxed) * 0.001f * rate,
                                                            (memFloats_ - from) / 2 - 1));
        t.run = true;
    }
    // Let go: back to the sound. Pressed again on the way, it first gets there.
    if (!on) t.leaving = true;

    float* const ring = mem + from;
    const float back = 1.0f / (kTapeBackSec * rate);
    for (uint32_t i = 0; i < n; ++i) {
        // The head starts on the sound itself and only ever falls behind it,
        // so the tape needs nothing from before the hit.
        const float speed = t.at < t.total ? 1.0f - static_cast<float>(t.at) / static_cast<float>(t.total) : 0.0f;
        if (t.leaving) t.live = std::min(1.0f, t.live + back);
        float s[2] = {0.0f, 0.0f};
        if (speed > 0.0f) {
            ring[2 * t.at] = io[2 * i];
            ring[2 * t.at + 1] = io[2 * i + 1];
            const auto i0 = std::min(static_cast<uint32_t>(t.head), t.at);
            const uint32_t i1 = std::min(i0 + 1, t.at);
            const float f = t.head - static_cast<float>(i0);
            const float g = std::min(1.0f, speed * 8.0f);
            for (int ch = 0; ch < 2; ++ch) s[ch] = (ring[2 * i0 + ch] + f * (ring[2 * i1 + ch] - ring[2 * i0 + ch])) * g;
            t.head += speed;
            ++t.at;
        }
        for (int ch = 0; ch < 2; ++ch) io[2 * i + ch] = s[ch] + (io[2 * i + ch] - s[ch]) * t.live;
    }
    if (t.live >= 1.0f) t.run = false;
}

} // namespace crosspad
