// SPDX-License-Identifier: GPL-3.0-or-later
#include "KitJsonParser.hpp"

#include <cstring>
#include <limits>
#include <type_traits>

namespace crosspad {

namespace {

long clampLong(long v, long lo, long hi) { return v < lo ? lo : (v > hi ? hi : v); }

uint8_t clampU8(long v, long lo, long hi) { return static_cast<uint8_t>(clampLong(v, lo, hi)); }

/* A pad's "synth" block: a preset to start from, then any key given over it.
 * Hand-written kits can say as little as {"preset": "snare"}. */
void parseDrum(JsonObjectConst o, DrumSynthParams& d)
{
    DrumPreset preset = DrumPreset::Kick;
    const bool named = drumPresetFromName(o["preset"] | "", preset);
    d = DrumSynthParams::fromPreset(preset);
    if (!named && !o["preset"].isNull()) d.preset = DrumPreset::Custom;

    bool edited = false;
    auto num = [&](const char* key, auto& field) {
        JsonVariantConst v = o[key];
        if (!v.is<long>()) return;
        using T = std::remove_reference_t<decltype(field)>;
        long x = v.as<long>();
        const long lo = static_cast<long>(std::numeric_limits<T>::min());
        const long hi = static_cast<long>(std::numeric_limits<T>::max());
        if (x < lo) x = lo;
        if (x > hi) x = hi;
        const T was = field;
        field = static_cast<T>(x);
        edited |= field != was;
    };
    DrumWave w;
    if (drumWaveFromName(o["wave"] | "", w)) { edited |= w != d.wave; d.wave = w; }
    DrumFilter f;
    if (drumFilterFromName(o["filter"] | "", f)) { edited |= f != d.filter; d.filter = f; }
    num("tone_hz", d.toneHz);
    num("tone_level", d.toneLevel);
    num("tone_decay", d.toneDecay);
    num("pitch", d.pitchSemis);
    num("pitch_decay", d.pitchDecay);
    num("noise_level", d.noiseLevel);
    num("noise_decay", d.noiseDecay);
    num("cutoff", d.cutoffHz);
    num("resonance", d.resonance);
    num("claps", d.claps);
    num("clap_gap", d.clapGapMs);
    num("drive", d.drive);
    if (edited && named) d.preset = DrumPreset::Custom;
    d.clamp();
}

/* A pad's "fx" block: its type, and any number over that type's defaults. A
 * type this version does not know leaves the pad without one. */
PadFx parseFx(JsonObjectConst o)
{
    PadFx f = PadFx::defaults(padFxFromName(o["type"] | ""));
    if (!f.any()) return f;
    const char* mode = o["mode"] | "";
    if (std::strcmp(mode, "toggle") == 0) f.toggle = true;
    if (std::strcmp(mode, "hold") == 0)   f.toggle = false;
    f.hz = static_cast<uint16_t>(clampLong(o["hz"] | static_cast<long>(f.hz), 0, 65535));
    f.ms = static_cast<uint16_t>(clampLong(o["ms"] | static_cast<long>(f.ms), 0, 65535));
    f.feedback = clampU8(o["feedback"] | static_cast<long>(f.feedback), 0, 255);
    f.wet = clampU8(o["wet"] | static_cast<long>(f.wet), 0, 255);
    f.clamp();
    return f;
}

void serializeFx(const PadFx& f, JsonObject o)
{
    o["type"] = padFxName(f.type);
    o["mode"] = f.toggle ? "toggle" : "hold";
    if (f.hz) o["hz"] = f.hz;
    o["ms"] = f.ms;
    if (f.type == PadFxType::Delay) {
        o["feedback"] = f.feedback;
        o["wet"] = f.wet;
    }
}

void serializeDrum(const DrumSynthParams& d, JsonObject o)
{
    o["preset"]      = drumPresetName(d.preset);
    o["wave"]        = drumWaveName(d.wave);
    o["tone_hz"]     = d.toneHz;
    o["tone_level"]  = d.toneLevel;
    o["tone_decay"]  = d.toneDecay;
    o["pitch"]       = d.pitchSemis;
    o["pitch_decay"] = d.pitchDecay;
    o["noise_level"] = d.noiseLevel;
    o["noise_decay"] = d.noiseDecay;
    o["filter"]      = drumFilterName(d.filter);
    o["cutoff"]      = d.cutoffHz;
    o["resonance"]   = d.resonance;
    if (d.claps > 1) {
        o["claps"]    = d.claps;
        o["clap_gap"] = d.clapGapMs;
    }
    o["drive"]       = d.drive;
}

} // namespace

bool kit_parse_instrument(KitInfo& kit, JsonDocument& doc)
{
    kit.engine     = KitEngine::Sampler;
    kit.instrument = InstrumentSpec();

    const char* engine = doc["engine"] | "";
    if (std::strcmp(engine, "slice") == 0) { kit.engine = KitEngine::Slice; return true; }
    if (std::strcmp(engine, "pitched") != 0) return true;   // sampler, or unknown
    kit.engine = KitEngine::Pitched;

    JsonObject inst = doc["instrument"].as<JsonObject>();
    if (inst.isNull()) return true;

    InstrumentSpec& spec = kit.instrument;

    JsonArray zones = inst["zones"].as<JsonArray>();
    if (!zones.isNull()) {
        for (JsonObject z : zones) {
            if (spec.zones.size() >= kInstrumentMaxZones) break;

            const char* sample = z["sample"] | "";
            if (sample[0] == 0) continue;                   // a zone without a file is nothing

            InstrumentZoneSpec zone;
            zone.sample = sample;

            JsonVariant root = z["root"];
            // A number is the root note (57 or 57.5); "auto", anything else or
            // absent leaves -1 for the load-time pitch detector.
            if (!root.is<const char*>() && root.is<float>())
                zone.root = root.as<float>();

            zone.loopStart = z["loop_start"] | (uint32_t)0;
            zone.loopEnd   = z["loop_end"]   | (uint32_t)0;
            zone.loopXfade = z["loop_xfade"] | (uint32_t)0;
            /* A note used to begin at the loop start, attack or not; a file
             * written before "start" existed keeps sounding that way. */
            const uint32_t legacyStart = zone.loopEnd > zone.loopStart ? zone.loopStart : 0;
            zone.start = z["start"] | legacyStart;

            spec.zones.push_back(zone);
        }
    }

    JsonArray padNotes = inst["pad_notes"].as<JsonArray>();
    if (!padNotes.isNull() && padNotes.size() == (size_t)KIT_PADS) {
        uint8_t staged[KIT_PADS];
        bool    ok = true;
        int     i  = 0;
        for (JsonVariant v : padNotes) {
            if (!v.is<int>()) { ok = false; break; }
            int note = v.as<int>();
            if (note < 0 || note > 127) { ok = false; break; }
            staged[i++] = static_cast<uint8_t>(note);
        }
        if (ok) {
            std::memcpy(spec.padNotes, staged, sizeof(staged));
            spec.padNotesSet = true;
        }
    }

    spec.baseNote  = clampU8(inst["base_note"] | 60, 0, 127);
    spec.releaseMs = static_cast<uint16_t>(inst["release_ms"] | 150);
    spec.attackMs  = static_cast<uint16_t>(inst["attack_ms"]  | 2);
    spec.maxVoices = clampU8(inst["max_voices"] | 24, 1, 32);

    kit.total_samples = static_cast<int>(spec.zones.size());
    return true;
}

bool kit_parse_metadata(KitInfo& kit, JsonDocument& doc)
{
    kit.name        = doc["name"]        | "Kit";
    kit.author      = doc["author"]      | "";
    kit.description = doc["description"] | "";
    kit.version     = doc["version"]     | "";
    kit.created_at  = doc["created_at"]  | "";
    kit.category    = doc["category"]    | "";
    kit.own         = doc["own"]         | false;
    kit.bpm         = doc["bpm"]         | (uint16_t)0;
    kit.keepRate    = doc["keep_rate"]   | false;
    const int pitch = doc["pitch"] | 0;
    kit.pitch       = static_cast<int8_t>(pitch < -24 ? -24 : pitch > 24 ? 24 : pitch);

    if (doc["type"].is<int>())
        kit.type = static_cast<KitInfo::Type>(doc["type"].as<int>());

    kit_parse_instrument(kit, doc);

    return true;
}

bool kit_parse_pads(KitInfo& kit, JsonDocument& doc)
{
    JsonArray padsArr = doc["pads"].as<JsonArray>();
    if (padsArr.isNull()) return false;

    kit.total_samples = 0;

    int padIdx = 0;
    for (JsonObject padObj : padsArr) {
        if (padIdx >= KIT_PADS) break;

        Pad& pad    = kit.pads[padIdx];
        pad.number  = padIdx;
        pad.note    = padObj["note"]          | (uint8_t)padIdx;
        pad.color   = padObj["color"]         | 0x20FF10u;
        pad.color_pressed = padObj["color_pressed"] | 0xFF1020u;
        pad.choke_group   = padObj["choke_group"]   | 0;
        pad.volume        = padObj["volume"]        | 100;
        pad.pan           = padObj["pan"]           | 0;
        pad.playbackMode  = padObj["playbackMode"]  | (uint8_t)0;
        pad.cycle         = padObj["cycle"]         | false;
        // crosspad.app exports "mode" (tap|hold|toggle|cycle) instead of the two keys above
        const char* mode  = padObj["mode"];
        if (mode && padObj["playbackMode"].isNull() && padObj["cycle"].isNull()) {
            if      (strcmp(mode, "hold") == 0)   pad.playbackMode = 1;
            else if (strcmp(mode, "toggle") == 0) pad.playbackMode = 2;
            else if (strcmp(mode, "cycle") == 0)  pad.cycle = true;
        }
        pad.pitch         = padObj["pitch"]         | 0;
        pad.hp            = padObj["hp"]            | 0;
        pad.lp            = padObj["lp"]            | 0;
        pad.reverse       = padObj["reverse"]       | false;
        pad.attack        = padObj["attack"]        | (uint16_t)0;
        /* "source": "synth" plays the drum synthesizer; the "synth" block is
         * its sound, kept even while the pad plays its samples. */
        const char* source = padObj["source"] | "";
        pad.synth = std::strcmp(source, "synth") == 0;
        pad.fx = std::strcmp(source, "fx") == 0 ? parseFx(padObj["fx"].as<JsonObjectConst>()) : PadFx();
        if (padObj["synth"].is<JsonObjectConst>()) parseDrum(padObj["synth"].as<JsonObjectConst>(), pad.drum);
        else                                       pad.drum = DrumSynthParams();

        pad.RemoveAllSamples();

        JsonVariant samplesVar = padObj["samples"];
        if (samplesVar.is<JsonArray>()) {
            for (JsonVariant sv : samplesVar.as<JsonArray>()) {
                std::string sampleName;
                uint32_t startF = 0, endF = 0;

                if (sv.is<const char*>()) {
                    sampleName = sv.as<const char*>();
                } else if (sv.is<JsonObject>()) {
                    // | "" — as<const char*>() is nullptr when "sample" is
                    // missing or not a string, and a null char* into a
                    // std::string is strlen(NULL) (a panic on the board).
                    sampleName = sv["sample"] | "";
                    startF     = sv["start"] | (uint32_t)0;
                    endF       = sv["end"]   | (uint32_t)0;
                }

                if (!sampleName.empty()) {
                    pad.AddSample(sampleName, false);
                    if (!pad.samples.empty()) {
                        pad.samples.back().start = startF;
                        pad.samples.back().end   = endF;
                    }
                }
            }
        }

        kit.total_samples += pad.sampleCount;
        padIdx++;
    }

    // A pitched kit's samples are its zones; the pads carry no files.
    if (kit.engine == KitEngine::Pitched)
        kit.total_samples = static_cast<int>(kit.instrument.zones.size());

    kit.parsed = true;
    return true;
}

bool kit_serialize(const KitInfo& kit, JsonDocument& doc)
{
    doc["name"]        = kit.name;
    doc["author"]      = kit.author;
    doc["description"] = kit.description;
    doc["version"]     = kit.version;
    doc["created_at"]  = kit.created_at;
    if (!kit.category.empty()) doc["category"] = kit.category;
    if (kit.own) doc["own"] = true;   // absent for a kit not made on the board
    if (kit.bpm) doc["bpm"] = kit.bpm;   // absent rather than 0 when unset
    if (kit.keepRate) doc["keep_rate"] = true;
    if (kit.pitch) doc["pitch"] = kit.pitch;   // semitones; absent is 0
    if (kit.engine == KitEngine::Slice) doc["engine"] = "slice";
    doc["type"]        = static_cast<int>(kit.type);

    if (kit.engine == KitEngine::Pitched) {
        doc["engine"] = "pitched";

        const InstrumentSpec& spec = kit.instrument;
        JsonObject inst = doc["instrument"].to<JsonObject>();

        JsonArray zones = inst["zones"].to<JsonArray>();
        for (const InstrumentZoneSpec& z : spec.zones) {
            JsonObject zo = zones.add<JsonObject>();
            zo["sample"] = z.sample;
            if (z.root < 0.0f) zo["root"] = "auto";
            else               zo["root"] = z.root;
            zo["loop_start"] = z.loopStart;
            zo["loop_end"]   = z.loopEnd;
            if (z.loopXfade) zo["loop_xfade"] = z.loopXfade;
            zo["start"]      = z.start;
        }

        if (spec.padNotesSet) {
            JsonArray notes = inst["pad_notes"].to<JsonArray>();
            for (int i = 0; i < KIT_PADS; i++) notes.add(spec.padNotes[i]);
        }

        inst["base_note"]  = spec.baseNote;
        inst["release_ms"] = spec.releaseMs;
        inst["attack_ms"]  = spec.attackMs;
        inst["max_voices"] = spec.maxVoices;
    }

    JsonArray padsArr = doc["pads"].to<JsonArray>();

    for (int i = 0; i < KIT_PADS; i++) {
        const Pad& pad = kit.pads[i];
        JsonObject padObj = padsArr.add<JsonObject>();

        padObj["note"]          = pad.note;
        padObj["color"]         = pad.color;
        padObj["color_pressed"] = pad.color_pressed;
        padObj["choke_group"]   = pad.choke_group;
        padObj["volume"]        = pad.volume;
        padObj["pan"]           = pad.pan;
        if (pad.pitch) padObj["pitch"] = pad.pitch;   // semitones; absent is 0
        if (pad.hp) padObj["hp"] = pad.hp;            // filter cutoffs in Hz; absent is off
        if (pad.lp) padObj["lp"] = pad.lp;
        if (pad.reverse) padObj["reverse"] = true;
        if (pad.attack) padObj["attack"] = pad.attack;   // ms; absent is the engine's own
        padObj["playbackMode"]  = pad.playbackMode;
        padObj["cycle"]         = pad.cycle;
        if (pad.synth) padObj["source"] = "synth";   // absent: its samples
        if (pad.fx.any()) {
            padObj["source"] = "fx";
            serializeFx(pad.fx, padObj["fx"].to<JsonObject>());
        }
        /* Written while it plays, or once it was made something else than the
         * default: a pad switched back to samples keeps its sound. */
        if (pad.synth || pad.drum != DrumSynthParams()) serializeDrum(pad.drum, padObj["synth"].to<JsonObject>());

        JsonArray samplesArr = padObj["samples"].to<JsonArray>();
        for (uint8_t s = 0; s < pad.sampleCount && s < (uint8_t)pad.samples.size(); s++) {
            JsonObject sampleObj = samplesArr.add<JsonObject>();
            sampleObj["sample"] = pad.samples[s].sample;
            sampleObj["start"]  = pad.samples[s].start;
            sampleObj["end"]    = pad.samples[s].end;
        }
    }

    return true;
}

} // namespace crosspad
