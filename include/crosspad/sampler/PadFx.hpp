// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file PadFx.hpp
 * @brief Pads that are effects: a kit's pads that change the sound of the
 *        others instead of playing one.
 *
 * A pad of a kit plays its samples, the drum synth, or -- `"source": "fx"` --
 * switches an effect over everything the kit's pads play:
 *
 *     { "source": "fx", "fx": { "type": "lowpass", "mode": "toggle", "hz": 500 } }
 *
 * Three parts, none of which knows a platform:
 *   - `PadFx`, what the kit says about such a pad (plain data);
 *   - `PadFxState`, which of them are on: toggle and hold, and letting go of
 *     everything when the kit or the pads' owner changes;
 *   - `PadFxChain`, the sound: low pass, high pass, delay, tape stop, in that
 *     order, on a stereo float block on the render thread.
 *
 * With nothing on and no tail ringing the chain is not run at all, so a kit
 * without such pads sounds bit for bit as it did.
 */

#include "crosspad/dsp/FxDsp.hpp"

#include <atomic>
#include <cstdint>

namespace crosspad {

enum class PadFxType : uint8_t { None, LowPass, HighPass, Delay, TapeStop };

/// A pad's effect, as the kit has it.
struct PadFx {
    PadFxType type = PadFxType::None;
    bool      toggle = false;   ///< on with one hit, off with the next; else on while held
    uint8_t   feedback = 0;     ///< delay, held: percent
    uint8_t   wet = 0;          ///< delay: level of the echoes, percent
    uint16_t  hz = 0;           ///< the filters: where the cutoff goes
    uint16_t  ms = 0;           ///< filters: the glide; delay: its time; tape stop: the run-down

    bool any() const { return type != PadFxType::None; }
    /// Does it need PadFxChain::attach()'s memory? The filters do not.
    bool wantsMemory() const { return type == PadFxType::Delay || type == PadFxType::TapeStop; }
    /// What a kit that names only the type gets.
    static PadFx defaults(PadFxType type);
    /// Every number into the range the chain takes.
    void clamp();
    bool operator==(const PadFx& o) const
    {
        return type == o.type && toggle == o.toggle && feedback == o.feedback && wet == o.wet &&
               hz == o.hz && ms == o.ms;
    }
    bool operator!=(const PadFx& o) const { return !(*this == o); }
};

const char* padFxName(PadFxType type);    ///< kit.json's: "lowpass", "highpass", "delay", "tapestop"
const char* padFxLabel(PadFxType type);   ///< the screen's: "LOW PASS" ...
const char* padFxShort(PadFxType type);   ///< a pad's corner: "LP", "HP", "DLY", "STOP"
PadFxType   padFxFromName(const char* name);   ///< None for anything else

/// Which effect pads are on. press() and release() come from the pads'
/// thread, on() from any.
class PadFxState {
public:
    static constexpr uint8_t kPads = 16;

    /// A hit on an effect pad. @return whether the pad is on now.
    bool press(uint8_t pad, const PadFx& fx);
    /// A pad let go, whatever it is now: one that was held goes off.
    /// @return true when that changed something.
    bool release(uint8_t pad);
    /// Everything off. @return the pads that were on, one bit each.
    uint16_t clear();

    bool on(uint8_t pad) const { return pad < kPads && (on_.load(std::memory_order_acquire) >> pad) & 1u; }
    /// Is an effect of this kind on, from any pad?
    bool typeOn(PadFxType type) const;
    PadFxType type(uint8_t pad) const { return pad < kPads ? type_[pad].load(std::memory_order_relaxed) : PadFxType::None; }

private:
    std::atomic<uint16_t> on_{0};
    std::atomic<uint16_t> held_{0};                 // of on_: those that go off on release
    std::atomic<PadFxType> type_[kPads] = {};       // of the pads that are or were on
};

/// The effects themselves. set(), clear() and kill() from any thread;
/// process() on the render thread, which allocates, locks and clears nothing.
class PadFxChain {
public:
    static constexpr float kMaxDelaySec = 0.6f;
    static constexpr float kMaxTapeSec  = 1.2f;

    /// Floats of memory the delay and the tape stop want. Without it (attach()
    /// never called) those two do nothing and the filters work.
    static uint32_t floatsFor(uint32_t rate);

    void setRate(uint32_t rate) { rate_.store(static_cast<float>(rate), std::memory_order_relaxed); }

    /// Hand over @p mem, floatsFor() floats; it need not be cleared.
    void attach(float* mem, uint32_t floats);
    /// Take the memory back. The caller frees it once inUse() is false.
    float* detach();
    bool attached() const { return mem_.load(std::memory_order_acquire) != nullptr; }
    bool inUse() const { return inUse_.load(std::memory_order_seq_cst); }

    /// An effect on, with @p fx's numbers, or off again.
    void set(const PadFx& fx, bool on);
    /// All off the way a finger would: the filters glide open, the echoes ring out.
    void clear() { want_.store(0, std::memory_order_release); }
    /// All off now: a fade of a few ms to the plain sound, no tail.
    void kill();

    /// False: the block needs no process(), it is right as it is.
    bool busy() const
    {
        return want_.load(std::memory_order_acquire) != 0 || running_.load(std::memory_order_acquire);
    }
    /// @p io is interleaved stereo, in place.
    void process(float* io, uint32_t frames);

private:
    static constexpr uint32_t kChunk = 32;

    static constexpr uint8_t bit(PadFxType t) { return static_cast<uint8_t>(1u << static_cast<uint8_t>(t)); }

    /// One filter that glides in from doing nothing and back.
    struct Filter {
        fxdsp::Svf svf[2];
        float pos = 0.0f;       // 0 = out of the way, 1 = at the pad's cutoff
        float wet = 0.0f;
        bool  run = false;
        void render(float* io, uint32_t n, bool on, bool high, float hz, float ms, float rate);
    };
    struct Echo {
        fxdsp::OnePole tone[2];
        uint32_t len = 0, pos = 0, age = 0;
        uint32_t quiet = 0;     // frames since something louder than nothing came out
        float send = 0.0f, feedback = 0.0f, wet = 0.0f;
        bool  run = false;
    };
    struct Tape {
        uint32_t at = 0;        // frames since the stop began
        uint32_t total = 0;     // the run-down, frames
        float head = 0.0f;
        float live = 0.0f;      // 0 = the tape, 1 = the sound itself again
        bool  run = false, leaving = false;
    };

    void echo(float* io, uint32_t n, bool on, float* mem, float rate);
    void tape(float* io, uint32_t n, bool on, float* mem, float rate);
    void forget();

    std::atomic<float>    rate_{44100.0f};
    std::atomic<float*>   mem_{nullptr};
    uint32_t              memFloats_ = 0;
    std::atomic<uint32_t> memGen_{0};           // one up with every attach()
    std::atomic<bool>     inUse_{false};
    std::atomic<uint8_t>  want_{0};
    std::atomic<bool>     kill_{false};
    std::atomic<bool>     running_{false};
    // The numbers of the pad each was switched on with.
    std::atomic<uint16_t> lpHz_{500}, lpMs_{400}, hpHz_{400}, hpMs_{250}, dlyMs_{375}, tapeMs_{900};
    std::atomic<uint8_t>  dlyFeedback_{85}, dlyWet_{70};

    // The render thread's own.
    Filter low_, high_;
    Echo   echo_;
    Tape   tape_;
    float  out_ = 0.0f;         // a kill's fade: 1 down to 0
    bool   killing_ = false;
    uint32_t genSeen_ = 0;      // the memory and the rate the effects above run on
    float    rateSeen_ = 0.0f;
};

} // namespace crosspad
