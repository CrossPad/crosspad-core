// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/settings/SettingsIo.hpp"
#include "crosspad/midi/MidiClock.hpp"

#include "../util/JsonFile.hpp"

#include <ArduinoJson.h>
#include <cstdio>
#include <cstring>
#include <memory>

namespace crosspad {
namespace {

constexpr const char* kKindAll  = "crosspad-settings";
constexpr const char* kKindPads = "crosspad-pads";

// Static strings — SettingsIoResult::error is a borrowed pointer the UI keeps
// after the call returns.
constexpr const char* kErrOpen      = "cannot open file";
constexpr const char* kErrWrite     = "write failed";
constexpr const char* kErrMemory    = "not enough memory";
constexpr const char* kErrParse     = "not valid JSON";
constexpr const char* kErrKind      = "not a CrossPad settings file";
constexpr const char* kErrVersion   = "file is newer than this firmware";
constexpr const char* kErrMalformed = "malformed settings file";

// ArduinoJson only ships Arduino Stream and std::istream adapters. stdio is
// the one file API shared by the device's SD VFS and the host, and it keeps
// <fstream>'s locale machinery off the LVGL task's stack.
struct FileReader {
    FILE* f;
    int read() { return fgetc(f); }
    size_t readBytes(char* buf, size_t n) { return fread(buf, 1, n, f); }
};

struct FileWriter {
    FILE* f;
    size_t write(uint8_t c) { return fputc((int)c, f) == EOF ? 0u : 1u; }
    size_t write(const uint8_t* s, size_t n) { return fwrite(s, 1, n, f); }
};

SettingsIoResult fail(const char* error, uint16_t version = 0) {
    SettingsIoResult r;
    r.error = error;
    r.version = version;
    return r;
}

SettingsIoResult okResult(uint16_t version) {
    SettingsIoResult r;
    r.ok = true;
    r.version = version;
    return r;
}

/// Same clamped read as Stm32Settings uses, for the scalars that live directly
/// on CrosspadSettings.
long long jsonInt(JsonVariantConst v, long long cur, long long lo, long long hi) {
    if (!v.is<long long>()) return cur;
    long long n = v.as<long long>();
    return n < lo ? lo : (n > hi ? hi : n);
}

SettingsIoResult writeDoc(const JsonDocument& doc, const char* path) {
    if (doc.overflowed()) return fail(kErrMemory);
    // Beside the file and swapped in whole: an export that fails leaves the one before.
    const std::string tmp = std::string(path) + ".tmp";
    FILE* f = fopen(tmp.c_str(), "w");
    if (!f) return fail(kErrOpen);

    FileWriter w{f};
    size_t written = serializeJson(doc, w);
    bool ioError = ferror(f) != 0;
    if (fclose(f) != 0 || ioError || written == 0) {
        remove(tmp.c_str());
        return fail(kErrWrite);
    }
    if (!swapInWritten(tmp, path)) return fail(kErrWrite);

    return okResult(kSettingsFileVersion);
}

/// Read the envelope and return the payload. Kind and version are checked
/// first, so a foreign or too-new file costs nothing but a parse.
SettingsIoResult readEnvelope(const char* path, const char* kind, const char* payloadKey,
                              JsonDocument& doc, JsonObject& payload) {
    FILE* f = fopen(path, "r");
    if (!f) return fail(kErrOpen);

    FileReader r{f};
    DeserializationError err = deserializeJson(doc, r);
    fclose(f);
    if (err) return fail(kErrParse);

    if (strcmp(doc["kind"] | "", kind) != 0) return fail(kErrKind);
    if (!doc["version"].is<long long>()) return fail(kErrMalformed);

    long long version = doc["version"].as<long long>();
    if (version < 1 || version > 0xFFFF) return fail(kErrMalformed);
    // Older files are fine (missing keys keep their value), but a newer schema
    // may reinterpret keys we already know.
    if (version > kSettingsFileVersion) return fail(kErrVersion, (uint16_t)version);

    if (!doc[payloadKey].is<JsonObject>()) return fail(kErrMalformed, (uint16_t)version);
    payload = doc[payloadKey].as<JsonObject>();
    return okResult((uint16_t)version);
}

} // namespace

SettingsIoResult settingsExportAll(const CrosspadSettings& s, const char* path) {
    JsonDocument doc;   // ArduinoJson v7 documents grow on demand — no capacity to size
    doc["kind"] = kKindAll;
    doc["version"] = kSettingsFileVersion;
    JsonObject out = doc["settings"].to<JsonObject>();

    JsonObject keypad = out["keypad"].to<JsonObject>();
    s.keypad.toJson(keypad);
    JsonObject stmRouting = out["stmRouting"].to<JsonObject>();
    s.stmRouting.toJson(stmRouting);
    JsonObject esp32Routing = out["esp32Routing"].to<JsonObject>();
    s.esp32Routing.toJson(esp32Routing);
    JsonObject wireless = out["wireless"].to<JsonObject>();
    s.wireless.toJson(wireless);

    JsonObject masterFX = out["masterFX"].to<JsonObject>();
    s.masterFX.toJson(masterFX);

    // AudioEngineSettings has no toJson: three fields, validated on import
    // against its own isValid* helpers and bounds.
    JsonObject audioEngine = out["audioEngine"].to<JsonObject>();
    audioEngine["sampleRate"] = s.audioEngine.sampleRate;
    audioEngine["frameCount"] = s.audioEngine.frameCount;
    audioEngine["queueFrames"] = s.audioEngine.queueFrames;

    JsonObject vibration = out["vibration"].to<JsonObject>();
    s.vibration.toJson(vibration);
    JsonObject stm = out["stm"].to<JsonObject>();
    s.stm.toJson(stm);

    out["LCDbrightness"] = s.LCDbrightness;
    out["themeColorIndex"] = s.themeColorIndex;
    out["perfStatsFlags"] = s.perfStatsFlags;
    out["RGBbrightness"] = s.RGBbrightness;
    out["quickSettingsEnabled"] = s.quickSettingsEnabled;
    out["launcherStyle"] = (uint8_t)s.launcherStyle;
    out["touchSensitivity"] = (uint8_t)s.touchSensitivity;
    out["encoderAccel"] = (uint8_t)s.encoderAccel;
    out["AudioEngineEnabled"] = s.AudioEngineEnabled;
    out["usbAudioEnabled"] = s.usbAudioEnabled;
    out["usbSerialGuard"] = s.usbSerialGuard;
    out["computerControl"] = s.computerControl;
    out["usbAudioPreset"] = s.usbAudioPreset;
    out["usbAudioGainDb"] = s.usbAudioGainDb;
    out["recorderAutoTrim"] = s.recorderAutoTrim;
    out["midiClockSource"] = s.midiClockSource;
    out["midiClockFallback"] = s.midiClockFallback;
    out["Kit"] = s.Kit;

    return writeDoc(doc, path);
}

SettingsIoResult settingsImportAll(CrosspadSettings& s, const char* path) {
    JsonDocument doc;
    JsonObject in;
    SettingsIoResult res = readEnvelope(path, kKindAll, "settings", doc, in);
    if (!res.ok) return res;

    // Parse into a copy: the audio and STM tasks read the live settings, and a
    // half-applied file would reach the hardware. On the heap — this is a few
    // kB on the LVGL task's stack otherwise.
    std::unique_ptr<CrosspadSettings> tmp(new CrosspadSettings(s));

    if (in["keypad"].is<JsonObject>())       tmp->keypad.fromJson(in["keypad"]);
    if (in["stmRouting"].is<JsonObject>())   tmp->stmRouting.fromJson(in["stmRouting"]);
    if (in["esp32Routing"].is<JsonObject>()) tmp->esp32Routing.fromJson(in["esp32Routing"]);
    if (in["wireless"].is<JsonObject>())     tmp->wireless.fromJson(in["wireless"]);

    if (in["masterFX"].is<JsonObject>())     tmp->masterFX.fromJson(in["masterFX"]);

    if (in["audioEngine"].is<JsonObject>()) {
        JsonObject engine = in["audioEngine"].as<JsonObject>();
        uint32_t sampleRate = engine["sampleRate"] | tmp->audioEngine.sampleRate;
        uint32_t frameCount = engine["frameCount"] | tmp->audioEngine.frameCount;
        // Not clampable — only the enumerated values boot the I2S clock.
        if (AudioEngineSettings::isValidSampleRate(sampleRate)) tmp->audioEngine.sampleRate = sampleRate;
        if (AudioEngineSettings::isValidFrameCount(frameCount)) tmp->audioEngine.frameCount = frameCount;
        tmp->audioEngine.queueFrames = (uint32_t)jsonInt(engine["queueFrames"], (int)tmp->audioEngine.queueFrames,
                                                          0, (int)AudioEngineSettings::kMaxQueueFrames);
    }

    if (in["vibration"].is<JsonObject>()) tmp->vibration.fromJson(in["vibration"]);
    if (in["stm"].is<JsonObject>())       tmp->stm.fromJson(in["stm"]);

    // The panel floor, not 0: a backup written by an older core (or by hand) used to be
    // able to put a value into RAM that the loader itself refuses to load -- the two
    // clamps disagreed (loader 5..100, import 0..100) -- and that value reaches the
    // backlight straight through the import, which applies brightness live.
    tmp->LCDbrightness = (uint8_t)jsonInt(in["LCDbrightness"], tmp->LCDbrightness,
                                          (int)kLcdBrightnessMinPct, (int)kLcdBrightnessMaxPct);
    tmp->themeColorIndex = (uint8_t)jsonInt(in["themeColorIndex"], tmp->themeColorIndex, 0, 255);
    tmp->perfStatsFlags = (uint8_t)jsonInt(in["perfStatsFlags"], tmp->perfStatsFlags, 0, 7);
    // 0..255, the range the LEDs dim over and the sliders set -- not the panel's percent.
    tmp->RGBbrightness = (uint8_t)jsonInt(in["RGBbrightness"], tmp->RGBbrightness,
                                          0, (int)kPadBrightnessMax);
    tmp->quickSettingsEnabled = in["quickSettingsEnabled"] | tmp->quickSettingsEnabled;
    tmp->launcherStyle = (LauncherStyle)jsonInt(in["launcherStyle"], (int)tmp->launcherStyle,
                                                (int)LauncherStyle::Grid, (int)LauncherStyle::Pads);
    tmp->touchSensitivity = (TouchSensitivity)jsonInt(in["touchSensitivity"], (int)tmp->touchSensitivity,
                                                      (int)TouchSensitivity::Low, (int)TouchSensitivity::High);
    tmp->encoderAccel = (EncoderAccel)jsonInt(in["encoderAccel"], (int)tmp->encoderAccel,
                                              (int)EncoderAccel::Off, (int)EncoderAccel::Everywhere);
    tmp->AudioEngineEnabled = in["AudioEngineEnabled"] | tmp->AudioEngineEnabled;
    tmp->usbAudioEnabled = in["usbAudioEnabled"] | tmp->usbAudioEnabled;
    tmp->usbSerialGuard = in["usbSerialGuard"] | tmp->usbSerialGuard;
    tmp->computerControl = in["computerControl"] | tmp->computerControl;
    tmp->usbAudioPreset = in["usbAudioPreset"] | tmp->usbAudioPreset;
    tmp->usbAudioGainDb = in["usbAudioGainDb"] | tmp->usbAudioGainDb;
    /* A file written before this key keeps whatever the unit has, which for an
     * unprovisioned one is the load()'s false -- no version bump needed. */
    tmp->recorderAutoTrim = in["recorderAutoTrim"] | tmp->recorderAutoTrim;
    tmp->midiClockSource = (uint8_t)jsonInt(in["midiClockSource"], tmp->midiClockSource,
                                            0, MidiClock::kModeCount - 1);
    tmp->midiClockFallback = (uint8_t)jsonInt(in["midiClockFallback"], tmp->midiClockFallback,
                                              0, MidiClock::kFallbackCount - 1);
    tmp->Kit = (uint8_t)jsonInt(in["Kit"], tmp->Kit, 0, 255);

    s = *tmp;
    return res;
}

SettingsIoResult settingsExportPads(const CrosspadSettings& s, const char* path) {
    JsonDocument doc;
    doc["kind"] = kKindPads;
    doc["version"] = kSettingsFileVersion;
    JsonObject pads = doc["pads"].to<JsonObject>();
    s.stm.padsToJson(pads);

    return writeDoc(doc, path);
}

SettingsIoResult settingsImportPads(CrosspadSettings& s, const char* path) {
    JsonDocument doc;
    JsonObject in;
    SettingsIoResult res = readEnvelope(path, kKindPads, "pads", doc, in);
    if (!res.ok) return res;

    // The STM section only: everything outside pad tuning must survive.
    Stm32Settings tmp = s.stm;
    tmp.padsFromJson(in);
    s.stm = tmp;

    return res;
}

} // namespace crosspad
