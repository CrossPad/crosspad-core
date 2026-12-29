// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "crosspad/sampler/PadFx.hpp"
#include "crosspad/synth/DrumSynth.hpp"

#ifndef KIT_LOADER_MAX_SAMPLES_PER_PAD
#define KIT_LOADER_MAX_SAMPLES_PER_PAD 8
#endif

namespace crosspad {

class SampleSlot {
public:
    uint8_t slot = 0;
    std::string sample = "";
    uint32_t start = 0;
    uint32_t end = 0;

    SampleSlot(uint8_t s, std::string f) : slot(s), sample(f) {}
    SampleSlot(uint8_t s) : slot(s) { sample = std::to_string(s) + ".wav"; }

    bool isEmpty() {
        if (slot == 0) return true;
        return sample.size() < 4 || sample.compare(sample.size() - 4, 4, ".wav") != 0;
    }
};

class Pad {
public:
    uint8_t number = 0;
    uint32_t color = 0x20FF10;
    uint32_t color_pressed = 0xFF1020;
    int choke_group = 0;
    bool cycle = false;
    int pitch = 0;          // semitones, varispeed (SampleFx)
    uint16_t hp = 0;        // high pass cutoff in Hz, 0 = off
    uint16_t lp = 0;        // low pass cutoff in Hz, 0 = off
    bool reverse = false;   // played from its end to its start
    uint16_t attack = 0;    // ms the hit fades in over; 0 = the engine's own
    int volume = 100;
    int pan = 0;
    bool dirty = false;
    bool dirtyModified = false;
    uint8_t note = 0;
    uint8_t playbackMode = 0; // 0=one shot, 1=hold (stop on release), 2=loop (toggle)
    /// The pad plays the drum synthesizer instead of its samples (kit.json
    /// "source": "synth"). Its samples stay listed, so switching back finds them.
    bool synth = false;
    DrumSynthParams drum;     // the synth's sound, kit.json "synth": {...}
    /// Not None: the pad plays nothing, it switches this effect over what the
    /// others play (kit.json "source": "fx"). It wins over synth and samples.
    PadFx fx;

    std::vector<SampleSlot> samples;
    uint8_t sampleCount = 0;

    Pad() {}
    Pad(uint8_t n) : number(n), note(n) {}
    bool IsModified() { return dirty; }

    void AddDefaultSample() {
        if (sampleCount >= KIT_LOADER_MAX_SAMPLES_PER_PAD) return;
        samples.push_back(SampleSlot(++sampleCount));
    }

    bool AddSample(std::string sample, bool markDirty = true) {
        if (sampleCount >= KIT_LOADER_MAX_SAMPLES_PER_PAD) return false;
        samples.push_back(SampleSlot(++sampleCount, sample));
        if (markDirty) dirty = true;
        return true;
    }

    void RemoveSample(uint8_t index) {
        if (index < sampleCount) {
            dirty = true;
            samples.erase(samples.begin() + index);
            sampleCount--;
        } else if (sampleCount > 0) {
            dirty = true;
            samples.pop_back();
            sampleCount--;
        }
    }

    void RemoveAllSamples() {
        if (sampleCount > 0) dirty = true;
        samples.clear();
        sampleCount = 0;
    }

    void SetSample(uint8_t index, std::string sample) {
        if (index < sampleCount) {
            dirty = true;
            samples[index].sample = sample;
        }
    }

    void SwapSamples(uint8_t index1, uint8_t index2) {
        if (index1 < sampleCount && index2 < sampleCount) {
            dirty = true;
            std::swap(samples[index1], samples[index2]);
        }
    }

    uint8_t GetSampleCount() { return sampleCount; }

    void CopyFrom(const Pad& source) {
        uint8_t savedNumber = number;
        uint8_t savedNote = note;

        color = source.color;
        color_pressed = source.color_pressed;
        choke_group = source.choke_group;
        cycle = source.cycle;
        pitch = source.pitch;
        hp = source.hp;
        lp = source.lp;
        reverse = source.reverse;
        attack = source.attack;
        volume = source.volume;
        pan = source.pan;
        playbackMode = source.playbackMode;
        synth = source.synth;
        drum = source.drum;
        fx = source.fx;

        samples.clear();
        sampleCount = 0;
        for (uint8_t i = 0; i < source.sampleCount && i < KIT_LOADER_MAX_SAMPLES_PER_PAD; i++) {
            SampleSlot slot(i + 1, source.samples[i].sample);
            slot.start = source.samples[i].start;
            slot.end = source.samples[i].end;
            samples.push_back(slot);
            sampleCount++;
        }

        number = savedNumber;
        note = savedNote;
        dirty = true;
        dirtyModified = true;
    }
};

} // namespace crosspad
