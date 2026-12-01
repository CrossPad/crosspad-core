// SPDX-License-Identifier: GPL-3.0-or-later
// The panel brightness floor, measured and enforced in one place.
//
// Two things are pinned here, and they are different bugs:
//   1. the *number* -- a panel at 5, at 3 and at 0 is the same dark rectangle, so a floor
//      of 5 protects nothing (the frames and the table are in the header comment of
//      kLcdBrightnessMinPct);
//   2. the *two clamps that used to disagree* -- loadFrom enforced 5..100 while SettingsIo's
//      JSON import allowed 0..100, so a settings backup could carry a value the loader
//      would never have loaded, and the import hands that value to the backlight live.
#include <catch2/catch_test_macros.hpp>
#include "crosspad/settings/CrosspadSettings.hpp"
#include "crosspad/settings/IKeyValueStore.hpp"
#include "crosspad/settings/SettingsIo.hpp"

#include <cstdio>
#include <map>
#include <string>

using namespace crosspad;

namespace {

struct MemStore : public IKeyValueStore {
    std::map<std::string, bool> bools;
    std::map<std::string, uint8_t> u8s;
    std::map<std::string, int32_t> i32s;

    static std::string at(const char* ns, const char* key) {
        return std::string(ns) + '/' + key;
    }

    bool init() override { return true; }
    void saveBool(const char* ns, const char* key, bool v) override { bools[at(ns, key)] = v; }
    void saveU8(const char* ns, const char* key, uint8_t v) override { u8s[at(ns, key)] = v; }
    void saveI32(const char* ns, const char* key, int32_t v) override { i32s[at(ns, key)] = v; }
    bool readBool(const char* ns, const char* key, bool d) override {
        auto it = bools.find(at(ns, key));
        return it == bools.end() ? d : it->second;
    }
    uint8_t readU8(const char* ns, const char* key, uint8_t d) override {
        auto it = u8s.find(at(ns, key));
        return it == u8s.end() ? d : it->second;
    }
    int32_t readI32(const char* ns, const char* key, int32_t d) override {
        auto it = i32s.find(at(ns, key));
        return it == i32s.end() ? d : it->second;
    }
    void eraseAll() override { bools.clear(); u8s.clear(); i32s.clear(); }
};

// CrosspadSettings' constructor is private; a copy of the live singleton is what the
// other settings tests use for the same reason.
CrosspadSettings blank() { return *CrosspadSettings::getInstance(); }

struct TempJson {
    explicit TempJson(const char* name) : path(name) { remove(path.c_str()); }
    ~TempJson() { remove(path.c_str()); }
    void write(const char* text) {
        FILE* f = fopen(path.c_str(), "w");
        REQUIRE(f != nullptr);
        fputs(text, f);
        fclose(f);
    }
    const char* c_str() const { return path.c_str(); }
    std::string path;
};

uint8_t loadedLevel(uint8_t stored) {
    MemStore store;
    store.saveU8("cfg_display", "brightness", stored);
    CrosspadSettings s = blank();
    s.loadFrom(store);
    return s.LCDbrightness;
}

uint8_t importedLevel(const char* body) {
    TempJson file("cp_panel_floor.json");
    file.write(body);
    CrosspadSettings s = blank();
    s.LCDbrightness = 80;  // so a refused value is visible as "unchanged" or "floored"
    SettingsIoResult r = settingsImportAll(s, file.c_str());
    REQUIRE(r.ok);
    return s.LCDbrightness;
}

} // namespace

TEST_CASE("the panel floor is above the measured dead band", "[settings]") {
    // 5 was the old floor and measured indistinguishable from off: panel/desk 0.094 at 5,
    // 0.095 at 3, 0.100 at 0, with the internal contrast at 18 in all three (98 at 12).
    CHECK(kLcdBrightnessMinPct > 5);
    CHECK(kLcdBrightnessMinPct <= 20);  // not a second default brightness in disguise
    CHECK(kLcdBrightnessMaxPct == 100);
}

TEST_CASE("loadFrom refuses a panel level that leaves the screen unreadable", "[settings]") {
    CHECK(loadedLevel(0) == kLcdBrightnessMinPct);
    CHECK(loadedLevel(3) == kLcdBrightnessMinPct);
    CHECK(loadedLevel(5) == kLcdBrightnessMinPct);     // the old floor, now refused
    CHECK(loadedLevel(kLcdBrightnessMinPct - 1) == kLcdBrightnessMinPct);
    CHECK(loadedLevel(kLcdBrightnessMinPct) == kLcdBrightnessMinPct);
    CHECK(loadedLevel(42) == 42);                       // ordinary values are untouched
    CHECK(loadedLevel(100) == 100);
    CHECK(loadedLevel(137) == kLcdBrightnessMaxPct);    // a corrupt byte still cannot
}

TEST_CASE("the no-store default is not the floor's neighbour", "[settings]") {
    // Nothing saved yet: the panel comes up bright, not at the floor.
    MemStore store;
    CrosspadSettings s = blank();
    s.LCDbrightness = 0;
    s.loadFrom(store);
    CHECK(s.LCDbrightness == 100);
}

TEST_CASE("a settings backup cannot ask for a dead panel", "[settings]") {
    // Version-2 file, only the one field set: everything else keeps its current value.
    CHECK(importedLevel("{\"kind\":\"crosspad-settings\",\"version\":2,"
                        "\"settings\":{\"LCDbrightness\":0}}") == kLcdBrightnessMinPct);
    CHECK(importedLevel("{\"kind\":\"crosspad-settings\",\"version\":2,"
                        "\"settings\":{\"LCDbrightness\":5}}") == kLcdBrightnessMinPct);
    CHECK(importedLevel("{\"kind\":\"crosspad-settings\",\"version\":2,"
                        "\"settings\":{\"LCDbrightness\":10}}") == kLcdBrightnessMinPct);
    CHECK(importedLevel("{\"kind\":\"crosspad-settings\",\"version\":2,"
                        "\"settings\":{\"LCDbrightness\":25}}") == 25);
    CHECK(importedLevel("{\"kind\":\"crosspad-settings\",\"version\":2,"
                        "\"settings\":{\"LCDbrightness\":250}}") == kLcdBrightnessMaxPct);
}

TEST_CASE("export writes a level inside the range import will accept", "[settings]") {
    TempJson file("cp_panel_roundtrip.json");
    CrosspadSettings src = blank();
    src.LCDbrightness = loadedLevel(2);   // a stored dead value heals on load
    REQUIRE(src.LCDbrightness == kLcdBrightnessMinPct);
    SettingsIoResult wrote = settingsExportAll(src, file.c_str());
    REQUIRE(wrote.ok);

    CrosspadSettings dst = blank();
    dst.LCDbrightness = 70;
    SettingsIoResult read = settingsImportAll(dst, file.c_str());
    REQUIRE(read.ok);
    CHECK(dst.LCDbrightness == kLcdBrightnessMinPct);  // what export wrote is what import takes
}
