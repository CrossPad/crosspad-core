// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/midi/MidiClock.hpp"

#include <cmath>
#include <cstdlib>

namespace crosspad {

MidiClock::MidiClock(float bpm, int64_t nowUs) : bpm_(clampBpm(bpm))
{
    restartGenerator(nowUs);
}

float MidiClock::clampBpm(float bpm)
{
    if (!(bpm >= kMinBpm)) return kMinBpm;   // NaN lands here too
    if (bpm > kMaxBpm) return kMaxBpm;
    return bpm;
}

double MidiClock::periodUs() const
{
    return 60e6 / (double(kPpqn) * double(bpm_));
}

void MidiClock::restartGenerator(int64_t nowUs)
{
    genT0_ = nowUs;
    genN_  = 0;
}

void MidiClock::setSource(Source s)
{
    if (source_ == s) return;
    source_  = s;
    pending_ = true;
}

void MidiClock::markSourceHost(int64_t nowUs, Port port)
{
    lastHostUs_ = nowUs;
    hostPort_   = port;
    setSource(Source::Host);
}

MidiClock::Source MidiClock::idleSource() const
{
    /* AUTO and INTERNAL are the device's own clock until something drives it.
     * A fixed input with no fallback waits for that input from the start. */
    const bool fixed = mode_ == Mode::Usb || mode_ == Mode::MidiIn || mode_ == Mode::Ble;
    return (fixed && fallbackUs_ == kNever) ? Source::Waiting : Source::Internal;
}

bool MidiClock::modeAccepts(Port port) const
{
    switch (mode_) {
    case Mode::Auto:     return port == Port::Usb;   // as before the setting: the USB host only
    case Mode::Internal: return false;
    case Mode::Usb:      return port == Port::Usb;
    case Mode::MidiIn:   return port == Port::MidiIn;
    case Mode::Ble:      return port == Port::Ble;
    }
    return false;
}

bool MidiClock::accepts(Port port) const
{
    /* One input at a time: another one does not cut in while this one drives. */
    if (source_ == Source::Host && port != hostPort_) return false;
    return modeAccepts(port);
}

bool MidiClock::setMode(Mode mode, int64_t fallbackUs, int64_t nowUs)
{
    mode_       = (uint8_t)mode < kModeCount ? mode : Mode::Auto;
    fallbackUs_ = fallbackUs < 0 ? kNever : fallbackUs;
    if (source_ == Source::Host) {
        if (modeAccepts(hostPort_)) return false;   // the input that drives still may
        resetWindow();
    }
    const Source idle = idleSource();
    if (source_ == idle) return false;
    /* The host's transport is not the device's, and a Waiting device has none:
     * either way what ran has stopped, and the new source starts stopped. */
    const bool wasRunning = running_;
    running_ = false;
    if (idle == Source::Internal) restartGenerator(nowUs);
    setSource(idle);
    return wasRunning;
}

void MidiClock::resetWindow()
{
    count_ = 0;
    head_  = 0;
    sumT_  = 0;
    sumIT_ = 0;
}

bool MidiClock::hostTick(int64_t nowUs, Port port)
{
    if (!accepts(port)) return false;
    ++ticksIn_;
    if (count_ > 0) {
        const int64_t gap = nowUs - lastTickUs_;
        lastGapUs_ = (int32_t)gap;
        if (gap <= 0 || gap > kRestartGapUs) resetWindow();
    }
    if (count_ < kWindow) {
        sumT_  += nowUs;
        sumIT_ += int64_t(count_) * nowUs;
        ++count_;
    } else {
        /* Slide: the oldest leaves, every other tick moves down one place. */
        const int64_t oldest = ticks_[head_];
        const int64_t rest   = sumT_ - oldest;
        sumIT_ = sumIT_ - rest + int64_t(kWindow - 1) * nowUs;
        sumT_  = rest + nowUs;
    }
    ticks_[head_] = nowUs;
    head_ = (head_ + 1) % kWindow;
    lastTickUs_ = nowUs;
    tickSinceStart_ = true;
    markSourceHost(nowUs, port);

    if (count_ < kMinEstimate) return true;
    const int64_t n    = count_;
    const int64_t si   = n * (n - 1) / 2;
    const int64_t sii  = (n - 1) * n * (2 * n - 1) / 6;
    const double  interval = double(n * sumIT_ - si * sumT_) / double(n * sii - si * si);
    if (count_ == kWindow) {
        const int32_t dev = (int32_t)std::llabs((long long)lastGapUs_ - std::llround(interval));
        if (dev > maxJitterUs_) maxJitterUs_ = dev;
    }
    bpm_ = clampBpm(float(60e6 / (double(kPpqn) * interval)));
    if (std::fabs(bpm_ - publishedBpm_) > kPublishDeltaBpm) pending_ = true;
    return true;
}

bool MidiClock::hostStart(int64_t nowUs, Port port)
{
    if (!accepts(port)) return false;
    running_ = true;
    tickSinceStart_ = false;
    resetWindow();              // a new take: its tempo owes nothing to the last
    markSourceHost(nowUs, port);
    return true;
}

bool MidiClock::hostContinue(int64_t nowUs, Port port)
{
    if (!accepts(port)) return false;
    running_ = true;
    tickSinceStart_ = false;
    markSourceHost(nowUs, port);
    return true;
}

bool MidiClock::hostStop(int64_t nowUs, Port port)
{
    if (!accepts(port)) return false;
    running_ = false;
    markSourceHost(nowUs, port);
    return true;
}

bool MidiClock::poll(int64_t nowUs)
{
    if (source_ != Source::Host) return false;
    /* With no fallback the source still stops counting as present after the
     * usual second: the device then waits (no clock of its own, the tempo
     * editable again) instead of taking over. */
    const bool never = fallbackUs_ == kNever;
    int64_t timeout = never ? kHostTimeoutUs : fallbackUs_;
    if (running_ && !tickSinceStart_ && timeout < kCountInTimeoutUs) timeout = kCountInTimeoutUs;
    if (nowUs - lastHostUs_ <= timeout) return false;
    resetWindow();
    if (never) {
        running_ = false;   // its transport went with it; a stop here could not clear it
        setSource(Source::Waiting);
        return false;
    }
    setSource(Source::Internal);
    restartGenerator(nowUs);
    return true;
}

void MidiClock::setBpm(float bpm, int64_t nowUs)
{
    (void)nowUs;
    if (source_ == Source::Host) return;
    const float b = clampBpm(bpm);
    if (std::fabs(b - bpm_) < 1e-3f) return;
    genT0_ = nextTickDue();
    genN_  = 0;
    bpm_   = b;
    if (std::fabs(bpm_ - publishedBpm_) > kPublishDeltaBpm) pending_ = true;
}

int64_t MidiClock::nextTickDue() const
{
    return genT0_ + (int64_t)std::llround(double(genN_) * periodUs());
}

void MidiClock::internalTickSent(int64_t nowUs)
{
    const int64_t late = nowUs - nextTickDue();
    ++ticksOut_;
    if (late > maxLateUs_) maxLateUs_ = (int32_t)late;
    if (late > (int64_t)periodUs()) {   // stalled: restart, never burst
        ++restarts_;
        restartGenerator(nowUs);
        genN_ = 1;
        return;
    }
    ++genN_;
}

void MidiClock::internalStart(int64_t nowUs)
{
    if (source_ != Source::Internal) return;
    running_ = true;
    restartGenerator(nowUs);
}

void MidiClock::internalStop(int64_t nowUs)
{
    (void)nowUs;
    if (source_ == Source::Host) return;
    running_ = false;
}

bool MidiClock::takeTempoChange(float& bpm, Source& source)
{
    if (source_ != publishedSource_) pending_ = true;
    if (!pending_) return false;
    pending_         = false;
    publishedBpm_    = bpm_;
    publishedSource_ = source_;
    bpm    = bpm_;
    source = source_;
    return true;
}

void MidiClock::resetStats()
{
    lastGapUs_   = 0;
    maxJitterUs_ = 0;
    maxLateUs_   = 0;
}

} // namespace crosspad
