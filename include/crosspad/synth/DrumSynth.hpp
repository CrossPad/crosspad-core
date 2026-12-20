// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file DrumSynth.hpp
 * @brief An analog-style drum voice: what a pad plays instead of a sample.
 *
 * The classic subtractive drum, as on the drum machines of the early eighties
 * and every "synth drum" module since -- two sources, each with its own
 * decaying level, summed:
 *
 * ```
 *   oscillator (sine / triangle / square) --- tone env ----------------+
 *        ^ pitch env (starts `pitchSemis` above, decays to the tone)   +--> drive --> out
 *   white noise --> state-variable filter (LP/BP/HP) --- noise env ----+
 *                                   ^ clap: the noise env struck `claps` times
 * ```
 *
 * A kick is the oscillator with a deep, fast pitch drop; a snare a body tone
 * and high-passed noise; a hat noise alone, high-passed; a clap band-passed
 * noise struck three or four times in quick succession before its tail.
 *
 * The parameters (`DrumSynthParams`) are a pad's, in the units a person turns
 * and a kit.json stores: hertz, milliseconds, semitones, percent. The voice
 * (`DrumVoice`) turns them into per-frame coefficients once, when the note
 * starts -- the exp(), tan() and pow() are there, never in render() -- and
 * then runs on multiplies and adds alone: no allocation, no lock, no table,
 * nothing shared between voices. The filter is the trapezoidal (TPT)
 * state-variable filter, which stays stable at every cutoff and resonance, so
 * no setting a pad can be given makes it blow up.
 *
 * Every envelope is exponential, decay measured to -60 dB. The voice ends by
 * itself once both of its sources are below -80 dB.
 */

#include <cstdint>

namespace crosspad {

/// The oscillator's shape.
enum class DrumWave : uint8_t { Sine = 0, Triangle = 1, Square = 2, Count };

/// What the filter on the noise passes.
enum class DrumFilter : uint8_t { LowPass = 0, BandPass = 1, HighPass = 2, Count };

/// The starting points a pad can be given. Custom: edited away from one.
enum class DrumPreset : uint8_t {
    Kick = 0,
    Snare,
    ClosedHat,
    OpenHat,
    Tom,
    Clap,
    Count,
    Custom = 0xFF,
};

/**
 * @brief One pad's drum sound. Plain data, ~24 bytes: in the kit model, the
 *        take and the engine's kit alike.
 */
struct DrumSynthParams {
    DrumPreset preset = DrumPreset::Kick;   ///< what it was made from; Custom once edited

    // ── Oscillator ──
    DrumWave wave       = DrumWave::Sine;
    uint16_t toneHz     = 50;     ///< where the pitch settles, 20..2000
    uint8_t  toneLevel  = 100;    ///< 0..100 %
    uint16_t toneDecay  = 450;    ///< ms to -60 dB, 5..4000

    // ── Pitch envelope ──
    int8_t   pitchSemis = 24;     ///< how far above the tone a hit starts, -48..48
    uint16_t pitchDecay = 120;    ///< ms to -60 dB, 1..2000

    // ── Noise ──
    uint8_t  noiseLevel = 12;     ///< 0..100 %
    uint16_t noiseDecay = 6;      ///< ms to -60 dB, 1..4000
    DrumFilter filter   = DrumFilter::LowPass;
    uint16_t cutoffHz   = 4000;   ///< 20..20000
    uint8_t  resonance  = 0;      ///< 0..100 %
    uint8_t  claps      = 1;      ///< times the noise is struck, 1..8 (a clap: 3-4)
    uint8_t  clapGapMs  = 10;     ///< between two strikes, 2..50

    // ── Output ──
    uint8_t  drive      = 15;     ///< 0..100 %: soft saturation, the analog edge

    bool operator==(const DrumSynthParams& o) const;
    bool operator!=(const DrumSynthParams& o) const { return !(*this == o); }

    /// Every field into its range: what a kit.json or an encoder hands over
    /// may be anything.
    void clamp();

    /// The preset's sound.
    static DrumSynthParams fromPreset(DrumPreset p);
};

/// "kick", "snare", "closed_hat", "open_hat", "tom", "clap"; "custom".
const char* drumPresetName(DrumPreset p);
/// Short labels for a button: KICK, SNARE, CH, OH, TOM, CLAP, CUSTOM.
const char* drumPresetLabel(DrumPreset p);
/// False for a name that is none of them (Custom is not looked up).
bool drumPresetFromName(const char* name, DrumPreset& out);
const char* drumWaveName(DrumWave w);           ///< "sine", "triangle", "square"
bool drumWaveFromName(const char* name, DrumWave& out);
const char* drumFilterName(DrumFilter f);       ///< "lp", "bp", "hp"
bool drumFilterFromName(const char* name, DrumFilter& out);

/**
 * @brief One sounding drum hit.
 *
 * start() on the note thread, render()/next() on the render thread, never at
 * the same time (the engine's voice states see to that). Trivially copyable,
 * no pointers: it can live in a voice slot that is reused for ever.
 */
class DrumVoice {
public:
    /**
     * @brief Begin a hit: everything that costs a transcendental is done here.
     * @param semitones the pad's own pitch and the hit's transpose: moves the
     *        tone and the noise filter together, so a hat tuned up is brighter.
     * @param seed the noise generator's start; any value (0 is replaced).
     */
    void start(const DrumSynthParams& p, uint32_t sampleRate, float semitones, uint32_t seed);

    /// The next frame, mono, about -1..+1. Only after start().
    inline float next();

    /// Both sources below -80 dB and no strike of a clap left to come.
    bool finished() const { return done_; }

    /// Add @p frames frames into the interleaved stereo @p out at the two
    /// gains. False once the voice has finished (frames after that are not
    /// written). For a host or a test; the sampler engine calls next().
    bool render(float* out, uint32_t frames, float gainL, float gainR);

private:
    // Oscillator
    float    phase_ = 0.0f;      ///< 0..1
    float    baseInc_ = 0.0f;    ///< cycles a frame at the settled tone
    float    pitchOct_ = 0.0f;   ///< the pitch envelope's depth, in octaves
    float    pitchEnv_ = 0.0f, pitchCoef_ = 0.0f;
    float    toneEnv_ = 0.0f, toneCoef_ = 0.0f;
    uint8_t  wave_ = 0;
    // Noise
    uint32_t rng_ = 1;
    float    noiseEnv_ = 0.0f, noiseCoef_ = 0.0f;
    float    noiseLevel_ = 0.0f;
    float    burstCoef_ = 0.0f;  ///< a clap's strike, before the last
    uint32_t burstLen_ = 0, burstAt_ = 0;
    uint8_t  burstsLeft_ = 0;    ///< strikes still to come after this one
    // Filter (TPT SVF)
    float    a1_ = 0.0f, a2_ = 0.0f, a3_ = 0.0f, k_ = 2.0f;
    float    ic1_ = 0.0f, ic2_ = 0.0f;
    uint8_t  filter_ = 0;
    // Output
    float    drive_ = 0.0f, driveNorm_ = 1.0f;
    uint32_t checkIn_ = 0;       ///< frames until the next end-of-sound test
    bool     done_ = true;

    static inline float fastExp2(float x);
    inline float osc(float inc);
    static inline float polyBlep(float t, float dt);
};

// ── The hot path, inline for the engine's render loop ────────────────────────

inline float DrumVoice::fastExp2(float x)
{
    /* 2^x for the pitch envelope, a frame at a time: the whole part as a
     * power of two, the fraction off a cubic (max error ~1e-4, a fiftieth of
     * a cent -- far below what a sweeping drum can show). */
    int i = static_cast<int>(x);
    if (x < 0.0f && static_cast<float>(i) != x) --i;   // floor
    const float f = x - static_cast<float>(i);
    float r = 1.0f + f * (0.6957779f + f * (0.2251908f + f * 0.0790313f));
    if (i > 0) {
        r *= static_cast<float>(1u << (i > 16 ? 16 : i));
    } else if (i < 0) {
        r /= static_cast<float>(1u << (-i > 16 ? 16 : -i));
    }
    return r;
}

inline float DrumVoice::polyBlep(float t, float dt)
{
    /* A band-limited step's residual, two frames wide, so the square does not
     * fold its edges back down as audible aliases at a tom's pitch. */
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}

inline float DrumVoice::osc(float inc)
{
    const float p = phase_;
    float s;
    switch (wave_) {
    case static_cast<uint8_t>(DrumWave::Triangle): {
        /* Starts at zero going up, as the sine does: no step at the hit. */
        float q = p + 0.75f;
        if (q >= 1.0f) q -= 1.0f;
        const float d = q - 0.5f;
        s = 4.0f * (d < 0.0f ? -d : d) - 1.0f;
        break;
    }
    case static_cast<uint8_t>(DrumWave::Square): {
        s = p < 0.5f ? 1.0f : -1.0f;
        s += polyBlep(p, inc);
        float h = p + 0.5f;
        if (h >= 1.0f) h -= 1.0f;
        s -= polyBlep(h, inc);
        break;
    }
    default: {
        /* sin(2 pi p) from a parabola and one correction: ~0.1 % off a true
         * sine, at a multiply-add's cost. */
        float t = p - 0.5f;                          // -0.5..0.5
        float y = 8.0f * t - 16.0f * t * (t < 0.0f ? -t : t);
        y = 0.225f * (y * (y < 0.0f ? -y : y) - y) + y;
        s = -y;                                      // sin(2 pi (t + 0.5)) = -sin(2 pi t)
        break;
    }
    }
    float np = p + inc;
    if (np >= 1.0f) np -= static_cast<float>(static_cast<int>(np));
    phase_ = np;
    return s;
}

inline float DrumVoice::next()
{
    // ── Tone, its pitch falling to where it settles ──
    float tone = 0.0f;
    if (toneEnv_ > 0.0f) {
        float inc = baseInc_;
        if (pitchOct_ != 0.0f) {
            inc *= fastExp2(pitchOct_ * pitchEnv_);
            pitchEnv_ *= pitchCoef_;
        }
        if (inc > 0.45f) inc = 0.45f;               // never past Nyquist
        tone = osc(inc) * toneEnv_;
        toneEnv_ *= toneCoef_;
    }

    // ── Noise through the filter ──
    float noise = 0.0f;
    if (noiseEnv_ > 0.0f || burstsLeft_) {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        const float v0 = static_cast<float>(static_cast<int32_t>(rng_)) * (1.0f / 2147483648.0f);
        const float v3 = v0 - ic2_;
        const float v1 = a1_ * ic1_ + a2_ * v3;
        const float v2 = ic2_ + a2_ * ic1_ + a3_ * v3;
        ic1_ = 2.0f * v1 - ic1_;
        ic2_ = 2.0f * v2 - ic2_;
        float f;
        if (filter_ == static_cast<uint8_t>(DrumFilter::LowPass))       f = v2;
        else if (filter_ == static_cast<uint8_t>(DrumFilter::BandPass)) f = k_ * v1;   // unity at the peak
        else                                                            f = v0 - k_ * v1 - v2;
        noise = f * noiseEnv_ * noiseLevel_;
        if (burstsLeft_) {
            /* A clap: short strikes, each one struck afresh, then the tail. */
            noiseEnv_ *= burstCoef_;
            if (++burstAt_ >= burstLen_) {
                burstAt_ = 0;
                noiseEnv_ = 1.0f;
                --burstsLeft_;
            }
        } else {
            noiseEnv_ *= noiseCoef_;
        }
    }

    float s = tone + noise;
    if (drive_ > 0.0f) {
        /* Soft clip, cubic: louder hits round off instead of breaking up. */
        float x = s * drive_;
        if (x > 1.0f) x = 1.0f;
        else if (x < -1.0f) x = -1.0f;
        s = (x - x * x * x * (1.0f / 3.0f)) * driveNorm_;
    }

    /* The end, looked for every 32 frames rather than every frame. */
    if (--checkIn_ == 0) {
        checkIn_ = 32;
        if (toneEnv_ < 1.0e-4f && noiseEnv_ * noiseLevel_ < 1.0e-4f && !burstsLeft_) {
            toneEnv_ = 0.0f;
            noiseEnv_ = 0.0f;
            done_ = true;
        }
    }
    return s;
}

} // namespace crosspad
