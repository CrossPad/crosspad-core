// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>

namespace crosspad {

/// One MIDI clock for the whole device. Follows an external 24-PPQN clock while
/// it arrives, and generates the clock from the device's own tempo when the
/// external clock is silent. Not thread-safe: the platform serialises every
/// call. Time is microseconds on any monotonic clock.
///
/// Which input may drive it is the Mode (a global setting): AUTO follows the
/// USB host and falls back to its own clock, INTERNAL never follows anything
/// (master), USB / MIDI IN / BLE follow that one input only. How long an
/// external clock may stay silent before the device takes over is the
/// fallback; kNever keeps the last tempo and waits for the source instead.
/// AUTO with kNever runs the device's own clock until a USB host first drives
/// it; after that it waits for the host like a fixed input (Waiting), until the
/// host comes back or the setting changes.
class MidiClock {
public:
    /// Internal: the generator runs. Host: an external input drives (any port,
    /// see hostPort()). Waiting: a fixed source with no fallback is silent --
    /// nothing is generated until it speaks again.
    enum class Source : uint8_t { Internal, Host, Waiting };
    /// The inputs a clock can arrive on.
    enum class Port : uint8_t { Usb, MidiIn, Ble };
    /// The Clock Source setting; the values are what NVS stores.
    enum class Mode : uint8_t { Auto, Internal, Usb, MidiIn, Ble };
    static constexpr uint8_t kModeCount = 5;
    /// The setting's labels, in Mode order, for a dropdown.
    static constexpr const char* kModeLabels = "Auto\nInternal\nUSB\nMIDI In\nBLE";

    static constexpr int64_t kNever = -1;
    /// The Clock Fallback setting: index (NVS) -> silence before the device
    /// takes over, kNever for never. Index 0 is today's 1 s.
    static constexpr uint8_t kFallbackCount = 6;
    static constexpr int64_t kFallbackUs[kFallbackCount] = {1000000, 2000000, 5000000, 10000000, 30000000, kNever};
    static constexpr const char* kFallbackLabels = "1 s\n2 s\n5 s\n10 s\n30 s\nNever";
    static int64_t fallbackUsAt(uint8_t index) { return index < kFallbackCount ? kFallbackUs[index] : kFallbackUs[0]; }

    static constexpr uint32_t kPpqn            = 24;
    static constexpr int64_t  kHostTimeoutUs   = 1000000;
    /// After a Start, how long the host may stay silent before its first tick
    /// (a count-in) without losing the clock.
    static constexpr int64_t  kCountInTimeoutUs = 8000000;
    /// A longer gap between two host ticks means the host stopped and played
    /// again: the tempo window starts over instead of averaging across it.
    static constexpr int64_t  kRestartGapUs    = 250000;
    static constexpr float    kPublishDeltaBpm = 0.05f;
    static constexpr float    kMinBpm          = 20.0f;
    static constexpr float    kMaxBpm          = 300.0f;

    explicit MidiClock(float bpm = 120.0f, int64_t nowUs = 0);

    /// The Clock Source setting and the fallback (kFallbackUs, or kNever).
    /// A source that no longer qualifies lets go at once, and the transport
    /// it ran stops: true when running() went from true to false here, so the
    /// platform sends the Stop (FC) its followers never got.
    bool setMode(Mode mode, int64_t fallbackUs, int64_t nowUs);
    Mode    mode() const       { return mode_; }
    int64_t fallbackUs() const { return fallbackUs_; }
    /// Whether a clock byte from @p port counts. The platform forwards a
    /// byte only when this said yes (the host* calls return it too).
    bool accepts(Port port) const;

    /// An external clock byte. False when the mode ignores @p port: the
    /// caller then neither forwards it nor moves the click.
    bool hostTick(int64_t nowUs, Port port);
    bool hostStart(int64_t nowUs, Port port);
    bool hostContinue(int64_t nowUs, Port port);
    bool hostStop(int64_t nowUs, Port port);
    /// The USB host's byte, as before the ports: the signatures a platform
    /// may hold as member pointers (void (MidiClock::*)(int64_t)).
    void hostTick(int64_t nowUs)     { (void)hostTick(nowUs, Port::Usb); }
    void hostStart(int64_t nowUs)    { (void)hostStart(nowUs, Port::Usb); }
    void hostContinue(int64_t nowUs) { (void)hostContinue(nowUs, Port::Usb); }
    void hostStop(int64_t nowUs)     { (void)hostStop(nowUs, Port::Usb); }
    /// The input that drives (or drove last) while source() is Host / Waiting.
    Port hostPort() const { return hostPort_; }

    /// True on the call that hands the clock back to the internal source.
    bool poll(int64_t nowUs);

    /// The device's own tempo (UI, kit). Ignored while the host drives.
    void setBpm(float bpm, int64_t nowUs);

    int64_t nextTickDue() const;
    void    internalTickSent(int64_t nowUs);
    void    tickForwarded() { ++ticksOut_; }
    /// The device's own click started / stopped: tick 0 is due at `nowUs`,
    /// so the first F8 lands on the click's beat. Start on the internal
    /// source only; stop also while Waiting (nothing else can clear it there).
    void    internalStart(int64_t nowUs);
    void    internalStop(int64_t nowUs);

    Source source() const  { return source_; }
    float  bpm() const     { return bpm_; }
    bool   running() const { return running_; }

    /// A tempo or source change worth telling the UI about, reported once.
    bool takeTempoChange(float& bpm, Source& source);

    uint32_t ticksIn() const     { return ticksIn_; }
    uint32_t ticksOut() const    { return ticksOut_; }
    int32_t  lastGapUs() const   { return lastGapUs_; }
    int32_t  maxJitterUs() const { return maxJitterUs_; }
    int32_t  maxLateUs() const   { return maxLateUs_; }
    /// Times the generator stalled for more than a period and restarted.
    uint32_t restarts() const    { return restarts_; }
    void     resetStats();

private:
    static float clampBpm(float bpm);
    double periodUs() const;
    void   restartGenerator(int64_t nowUs);
    void   markSourceHost(int64_t nowUs, Port port);
    /// What the device does without an external clock: generate, or wait.
    Source idleSource() const;
    bool   modeAccepts(Port port) const;
    void   setSource(Source s);

    /// Four beats. The tempo is the least-squares slope over the window: with
    /// ±1 ms of USB jitter on each tick a one-beat mean is off by up to 0.6 %
    /// at 174 BPM, the four-beat slope by ~0.05 % (3 sigma).
    static constexpr uint32_t kWindow = 4 * kPpqn + 1;
    /// Ticks needed before the first estimate: half a beat, refined as it fills.
    static constexpr uint32_t kMinEstimate = kPpqn / 2 + 1;

    void resetWindow();

    int64_t  ticks_[kWindow] = {};
    uint32_t count_ = 0;
    uint32_t head_  = 0;
    /* Running sums for the least-squares fit, O(1) per tick and exact in
     * integers: sum of t, and of i*t with i the tick's place in the window. */
    int64_t  sumT_  = 0;
    int64_t  sumIT_ = 0;
    int64_t  lastHostUs_ = 0;    // any host byte: keeps the host the source
    int64_t  lastTickUs_ = 0;    // host ticks only: the restart gap and jitter
    bool     tickSinceStart_ = false;

    Source source_  = Source::Internal;
    Port   hostPort_ = Port::Usb;
    Mode   mode_     = Mode::Auto;
    int64_t fallbackUs_ = kHostTimeoutUs;
    float  bpm_;
    bool   running_ = false;

    int64_t  genT0_ = 0;
    uint64_t genN_  = 0;

    bool   pending_ = true;
    float  publishedBpm_ = 0.0f;
    Source publishedSource_ = Source::Internal;

    uint32_t ticksIn_ = 0;
    uint32_t ticksOut_ = 0;
    int32_t  lastGapUs_ = 0;
    int32_t  maxJitterUs_ = 0;
    int32_t  maxLateUs_ = 0;
    uint32_t restarts_ = 0;
};

} // namespace crosspad
