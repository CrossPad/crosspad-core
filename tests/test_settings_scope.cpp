// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>
#include "crosspad/settings/SettingsScope.hpp"
#include "crosspad/settings/SettingsIo.hpp"

#include <cstdio>

using namespace crosspad;

TEST_CASE("per-firmware import keeps shared settings", "[settings][scope]") {
    CrosspadSettings& s = *CrosspadSettings::getInstance();
    const char* path = "scope_test_settings.json";

    s.LCDbrightness = 20; s.usbSerialGuard = false; s.themeColorIndex = 3; s.Kit = 5;
    s.midiClockSource = 0; s.midiClockFallback = 0;
    REQUIRE(settingsExportAll(s, path).ok);

    s.LCDbrightness = 90; s.usbSerialGuard = true; s.themeColorIndex = 1; s.Kit = 9;
    s.midiClockSource = 3; s.midiClockFallback = 5;   // MIDI In, Never
    REQUIRE(settingsImportPerFirmware(s, path).ok);

    CHECK(s.themeColorIndex == 3);      // per firmware: comes from the file
    CHECK(s.Kit == 5);
    CHECK(s.LCDbrightness == 90);       // shared: the device's value survives
    CHECK(s.usbSerialGuard == true);
    CHECK(s.midiClockSource == 3);
    CHECK(s.midiClockFallback == 5);
    s.midiClockSource = 0; s.midiClockFallback = 0;
    std::remove(path);
}

TEST_CASE("per-firmware import brings back pads set brighter than 100", "[settings][scope]") {
    // What a switch to another firmware and back does: the settings are written
    // out before the switch and read in at the first boot after the return.
    CrosspadSettings& s = *CrosspadSettings::getInstance();
    const uint8_t before = s.RGBbrightness;
    const char* path = "scope_test_pad_brightness.json";

    s.RGBbrightness = 200;
    REQUIRE(settingsExportAll(s, path).ok);

    s.RGBbrightness = 100;              // the other firmware's value
    REQUIRE(settingsImportPerFirmware(s, path).ok);
    CHECK((int)s.RGBbrightness == 200);

    s.RGBbrightness = before;
    std::remove(path);
}

TEST_CASE("a failed import changes nothing", "[settings][scope]") {
    CrosspadSettings& s = *CrosspadSettings::getInstance();
    s.themeColorIndex = 4;
    CHECK_FALSE(settingsImportPerFirmware(s, "does_not_exist.json").ok);
    CHECK(s.themeColorIndex == 4);
}
