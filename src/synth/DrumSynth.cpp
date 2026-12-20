// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/synth/DrumSynth.hpp"
#include "crosspad/dsp/DspMath.hpp"

#include <cmath>
#include <cstring>

namespace crosspad {

namespace {

template <class T>
T clampTo(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }

/// The per-frame multiplier that takes a level down 60 dB in @p ms.
float decayCoef(float ms, float rate)
{
    const float frames = ms * 0.001f * rate;
    if (frames <= 1.0f) return 0.0f;
    return std::exp(std::log(0.001f) / frames);
}

struct Named { const char* name; const char* label; };
constexpr Named kPresetNames[] = {
    {"kick", "KICK"}, {"snare", "SNARE"}, {"closed_hat", "CH"},
    {"open_hat", "OH"}, {"tom", "TOM"},   {"clap", "CLAP"},
};
static_assert(sizeof(kPresetNames) / sizeof(kPresetNames[0]) == static_cast<size_t>(DrumPreset::Count),
              "a name for every preset");
constexpr const char* kWaveNames[] = {"sine", "triangle", "square"};
constexpr const char* kFilterNames[] = {"lp", "bp", "hp"};

} // namespace

// ── Parameters ───────────────────────────────────────────────────────────────

bool DrumSynthParams::operator==(const DrumSynthParams& o) const
{
    return preset == o.preset && wave == o.wave && toneHz == o.toneHz && toneLevel == o.toneLevel &&
           toneDecay == o.toneDecay && pitchSemis == o.pitchSemis && pitchDecay == o.pitchDecay &&
           noiseLevel == o.noiseLevel && noiseDecay == o.noiseDecay && filter == o.filter &&
           cutoffHz == o.cutoffHz && resonance == o.resonance && claps == o.claps &&
           clapGapMs == o.clapGapMs && drive == o.drive;
}

void DrumSynthParams::clamp()
{
    if (static_cast<uint8_t>(wave) >= static_cast<uint8_t>(DrumWave::Count)) wave = DrumWave::Sine;
    if (static_cast<uint8_t>(filter) >= static_cast<uint8_t>(DrumFilter::Count)) filter = DrumFilter::HighPass;
    if (preset != DrumPreset::Custom && static_cast<uint8_t>(preset) >= static_cast<uint8_t>(DrumPreset::Count)) {
        preset = DrumPreset::Custom;
    }
    toneHz     = clampTo<uint16_t>(toneHz, 20, 2000);
    toneLevel  = clampTo<uint8_t>(toneLevel, 0, 100);
    toneDecay  = clampTo<uint16_t>(toneDecay, 5, 4000);
    pitchSemis = clampTo<int8_t>(pitchSemis, -48, 48);
    pitchDecay = clampTo<uint16_t>(pitchDecay, 1, 2000);
    noiseLevel = clampTo<uint8_t>(noiseLevel, 0, 100);
    noiseDecay = clampTo<uint16_t>(noiseDecay, 1, 4000);
    cutoffHz   = clampTo<uint16_t>(cutoffHz, 20, 20000);
    resonance  = clampTo<uint8_t>(resonance, 0, 100);
    claps      = clampTo<uint8_t>(claps, 1, 8);
    clapGapMs  = clampTo<uint8_t>(clapGapMs, 2, 50);
    drive      = clampTo<uint8_t>(drive, 0, 100);
}

DrumSynthParams DrumSynthParams::fromPreset(DrumPreset p)
{
    DrumSynthParams d;   // the defaults are the kick
    d.preset = p;
    switch (p) {
    case DrumPreset::Snare:
        d.wave = DrumWave::Triangle;
        d.toneHz = 185;    d.toneLevel = 55;  d.toneDecay = 140;
        d.pitchSemis = 7;  d.pitchDecay = 25;
        d.noiseLevel = 80; d.noiseDecay = 200;
        d.filter = DrumFilter::HighPass; d.cutoffHz = 1800; d.resonance = 15;
        d.drive = 10;
        break;
    case DrumPreset::ClosedHat:
        d.toneLevel = 0;
        d.pitchSemis = 0;
        d.noiseLevel = 90; d.noiseDecay = 55;
        d.filter = DrumFilter::HighPass; d.cutoffHz = 7500; d.resonance = 30;
        d.drive = 0;
        break;
    case DrumPreset::OpenHat:
        d.toneLevel = 0;
        d.pitchSemis = 0;
        d.noiseLevel = 85; d.noiseDecay = 420;
        d.filter = DrumFilter::HighPass; d.cutoffHz = 6500; d.resonance = 30;
        d.drive = 0;
        break;
    case DrumPreset::Tom:
        d.toneHz = 110;    d.toneLevel = 100; d.toneDecay = 350;
        d.pitchSemis = 10; d.pitchDecay = 80;
        d.noiseLevel = 10; d.noiseDecay = 25;
        d.filter = DrumFilter::LowPass; d.cutoffHz = 3000;
        d.drive = 10;
        break;
    case DrumPreset::Clap:
        d.toneLevel = 0;
        d.pitchSemis = 0;
        d.noiseLevel = 100; d.noiseDecay = 180;
        d.filter = DrumFilter::BandPass; d.cutoffHz = 1200; d.resonance = 35;
        d.claps = 4;       d.clapGapMs = 9;
        d.drive = 20;
        break;
    case DrumPreset::Kick:
    default:
        /* The defaults: 50 Hz, falling two octaves onto it over the first
         * ~100 ms, a click of low-passed noise on top. */
        d.preset = DrumPreset::Kick;
        break;
    }
    return d;
}

const char* drumPresetName(DrumPreset p)
{
    const auto i = static_cast<size_t>(p);
    return i < static_cast<size_t>(DrumPreset::Count) ? kPresetNames[i].name : "custom";
}

const char* drumPresetLabel(DrumPreset p)
{
    const auto i = static_cast<size_t>(p);
    return i < static_cast<size_t>(DrumPreset::Count) ? kPresetNames[i].label : "CUSTOM";
}

bool drumPresetFromName(const char* name, DrumPreset& out)
{
    if (!name) return false;
    for (size_t i = 0; i < static_cast<size_t>(DrumPreset::Count); ++i) {
        if (std::strcmp(name, kPresetNames[i].name) == 0) {
            out = static_cast<DrumPreset>(i);
            return true;
        }
    }
    return false;
}

const char* drumWaveName(DrumWave w)
{
    const auto i = static_cast<size_t>(w);
    return i < static_cast<size_t>(DrumWave::Count) ? kWaveNames[i] : kWaveNames[0];
}

bool drumWaveFromName(const char* name, DrumWave& out)
{
    if (!name) return false;
    for (size_t i = 0; i < static_cast<size_t>(DrumWave::Count); ++i) {
        if (std::strcmp(name, kWaveNames[i]) == 0) {
            out = static_cast<DrumWave>(i);
            return true;
        }
    }
    return false;
}

const char* drumFilterName(DrumFilter f)
{
    const auto i = static_cast<size_t>(f);
    return i < static_cast<size_t>(DrumFilter::Count) ? kFilterNames[i] : kFilterNames[0];
}

bool drumFilterFromName(const char* name, DrumFilter& out)
{
    if (!name) return false;
    for (size_t i = 0; i < static_cast<size_t>(DrumFilter::Count); ++i) {
        if (std::strcmp(name, kFilterNames[i]) == 0) {
            out = static_cast<DrumFilter>(i);
            return true;
        }
    }
    return false;
}

// ── The voice ────────────────────────────────────────────────────────────────

void DrumVoice::start(const DrumSynthParams& in, uint32_t sampleRate, float semitones, uint32_t seed)
{
    DrumSynthParams p = in;
    p.clamp();
    const float rate = static_cast<float>(sampleRate ? sampleRate : 44100);
    const float tune = std::pow(2.0f, semitones / 12.0f);

    phase_ = 0.0f;   // a sine and the triangle start on zero: no click at the hit
    wave_ = static_cast<uint8_t>(p.wave);
    baseInc_ = static_cast<float>(p.toneHz) * tune / rate;
    pitchOct_ = static_cast<float>(p.pitchSemis) / 12.0f;
    pitchEnv_ = 1.0f;
    pitchCoef_ = decayCoef(p.pitchDecay, rate);
    toneEnv_ = p.toneLevel * 0.01f;
    toneCoef_ = decayCoef(p.toneDecay, rate);

    rng_ = seed ? seed : 0x9E3779B9u;
    noiseLevel_ = p.noiseLevel * 0.01f;
    noiseEnv_ = noiseLevel_ > 0.0f ? 1.0f : 0.0f;
    noiseCoef_ = decayCoef(p.noiseDecay, rate);
    burstsLeft_ = noiseLevel_ > 0.0f && p.claps > 1 ? static_cast<uint8_t>(p.claps - 1) : 0;
    burstLen_ = static_cast<uint32_t>(p.clapGapMs * 0.001f * rate);
    if (burstLen_ == 0) burstLen_ = 1;
    burstAt_ = 0;
    /* Each strike down 40 dB by the next: distinct, as hands are. */
    burstCoef_ = std::exp(std::log(0.01f) / static_cast<float>(burstLen_));

    /* The filter moves with the tuning, so a pad pitched up is brighter. */
    float fc = static_cast<float>(p.cutoffHz) * tune;
    if (fc > 0.45f * rate) fc = 0.45f * rate;
    if (fc < 10.0f) fc = 10.0f;
    const float g = std::tan(static_cast<float>(kPi) * fc / rate);
    k_ = 2.0f - 1.96f * (p.resonance * 0.01f);   // 2 (none) .. 0.04 (a ring, never unstable)
    a1_ = 1.0f / (1.0f + g * (g + k_));
    a2_ = g * a1_;
    a3_ = g * a2_;
    ic1_ = ic2_ = 0.0f;
    filter_ = static_cast<uint8_t>(p.filter);

    /* Drive from 1x to 4x into the clip; the clip tops out at 2/3, so 1.5
     * brings a full-scale hit back to about full scale. */
    if (p.drive) {
        drive_ = 1.0f + 3.0f * (p.drive * 0.01f);
        driveNorm_ = 1.5f;
    } else {
        drive_ = 0.0f;
        driveNorm_ = 1.0f;
    }

    checkIn_ = 32;
    done_ = toneEnv_ <= 0.0f && noiseEnv_ <= 0.0f;
}

bool DrumVoice::render(float* out, uint32_t frames, float gainL, float gainR)
{
    for (uint32_t i = 0; i < frames; ++i) {
        if (done_) return false;
        const float s = next();
        out[2 * i]     += s * gainL;
        out[2 * i + 1] += s * gainR;
    }
    return !done_;
}

} // namespace crosspad
