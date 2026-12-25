// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file CrosspadSettings.hpp
 * @brief Portable settings container with IKeyValueStore-based persistence
 *
 * Field-to-key mapping is defined here so it's consistent across all platforms.
 * Platform-specific IKeyValueStore implementations provide the actual storage
 * (NVS on ESP-IDF, SPIFFS on Arduino, filesystem on Linux).
 */

#include "crosspad/settings/KeypadSettings.hpp"
#include "crosspad/settings/STMRoutingSettings.hpp"
#include "crosspad/settings/ESPRoutingSettings.hpp"
#include "crosspad/settings/WirelessSettings.hpp"
#include "crosspad/settings/AudioSettings.hpp"
#include "crosspad/settings/AudioEngineSettings.hpp"
#include "crosspad/settings/VibrationSettings.hpp"
#include "crosspad/settings/Stm32Settings.hpp"
#include "crosspad/settings/ImuMidiSettings.hpp"
#include "crosspad/settings/IKeyValueStore.hpp"

namespace crosspad {

static constexpr int CROSSPAD_MAX_PADS = 16;

/// What the home screen is -- where the board opens and where closing the
/// last app lands: the icon grid, a list with a line about each app, or the
/// pad map, a picture of the 16 pads where hitting one opens its app (and
/// MODE on the transport bar brings it up over any app). A setting, not a
/// build choice -- all three ship.
enum class LauncherStyle : uint8_t { Grid, List, Pads };

/// How light a touch the screen answers to. Low is what the panel always ran
/// at and stays the default; Medium and High take a lighter touch. The
/// platform maps each level to its controller's threshold.
enum class TouchSensitivity : uint8_t { Low, Medium, High };

/// Where a fast turn of the navigation encoder steps further than one unit a
/// detent: never, only while a value is being edited, or also while the focus
/// is walked. A control that steps its own way (a FINE or FAST of its own)
/// is never sped up, whatever this says.
enum class EncoderAccel : uint8_t { Off, Edit, Everywhere };

/// The panel's floor, in percent, and the one place that number lives: the loader
/// (`loadFrom`), the JSON import (`SettingsIo`) and both sliders (Settings -> Display and
/// the quick-settings drawer, crosspad-gui) all read this constant, so they cannot drift.
///
/// It used to be 5, and 5 is inside the dead band. Measured on a v2 bench board on
/// 2026-12-01 with platform-idf's `tools/panel_ladder.py` (webcam frames; panel rectangle
/// over a same-frame desk reference, so the camera's gain and white balance cancel; and
/// the contrast *inside* the panel rectangle as p95-p5 on a 32x32 area-averaged grid):
///
///   LCD %      100    60    40    25    18    12    10     8     5     3     0
///   panel/desk .79   .55   .37   .25   .21   .17   .15   .12   .090  .089  .094
///   spread    172   164   139   104    81    61    49    31    19    18    19
///
/// 5, 3 and 0 are indistinguishable from each other -- that spread of 18 is what an unlit
/// panel looks like -- so a UI whose bottom end is 5 offers a screen that reads as broken.
/// A human report said exactly that ("I set the brightness to zero in the menu and now it
/// is pitch black"). 8 still shows content; 10 is chosen with a margin above the band, and
/// it costs little: the panel is at a tenth of its drive either way. This is a floor on
/// what a user can be left with, not on what the device may briefly show -- the boot
/// splash's fade, the dim state's `min(8, ...)` cap and the forced-dark writes during
/// soft-off all bypass it on purpose (platform-idf documents that).
constexpr uint8_t kLcdBrightnessMinPct = 10;
constexpr uint8_t kLcdBrightnessMaxPct = 100;

/// Top of `CrosspadSettings::RGBbrightness`. The pad LED setting is not a percent: it is
/// the factor `PadLedController::applyBrightness()` hands to `RgbColor::Dim()`, which
/// divides by 255. The default 100 is 39 % of full drive, and every slider that edits
/// it runs 0..255.
constexpr uint8_t kPadBrightnessMax = 255;

class CrosspadSettings {
public:
    static CrosspadSettings* getInstance() {
        if (instance == nullptr) {
            instance = new CrosspadSettings();
        }
        return instance;
    }

    /// Load all settings from a key-value store
    void loadFrom(IKeyValueStore& store);

    /// Save all settings to a key-value store
    void saveTo(IKeyValueStore& store);

    KeypadSettings keypad;
    STMRoutingSettings stmRouting;
    ESPRoutingSettings esp32Routing;
    WirelessSettings wireless;
    AudioSettings audio[CROSSPAD_MAX_PADS];
    AudioSettings previewAudio;
    AudioSettings masterFX;
    AudioEngineSettings audioEngine;
    VibrationSettings vibration;
    ImuMidiSettings imuMidi;
    Stm32Settings stm;
    uint8_t LCDbrightness;
    uint8_t themeColorIndex;
    uint8_t perfStatsFlags;   // bitfield: bit0=FPS, bit1=CPU, bit2=MEM
    uint8_t RGBbrightness;    // pad LED dim factor, 0..kPadBrightnessMax (not a percent)
    bool quickSettingsEnabled; // status-bar drawer (header dropdown + arrow) enabled
    LauncherStyle launcherStyle;
    TouchSensitivity touchSensitivity;
    EncoderAccel encoderAccel;
    bool AudioEngineEnabled;
    /// Preferred USB device profile applied at boot: true = USB Audio (UAC2),
    /// false = CDC+MIDI. Switching re-enumerates the device. Audio is the
    /// default because that is what the instrument is for; it costs the CDC
    /// endpoint, so a board in it is reached over SysEx on USB MIDI, which
    /// exists in both profiles.
    bool usbAudioEnabled;
    /// Ask on the device before a host-originated switch to the CDC profile
    /// (SysEx 0x1B 0x01) is honoured. The CDC profile is the console, OTA and
    /// file plane, so an unknown computer should not get it unattended. The
    /// switch back to audio, the Settings dropdown and CDC USB_DEFAULT never ask.
    bool usbSerialGuard;
    /// The computer that shows this CrossPad (crosspad/live/) may also play and
    /// operate it: InputWire.hpp.
    bool computerControl;
    /// What the USB host records, as an index into the platform's route preset
    /// table (0 = built-in microphones). Re-applied at boot so a device set up
    /// once keeps recording the same source. 0x7F means the routing was put
    /// somewhere no preset describes and should not be re-applied.
    uint8_t usbAudioPreset;
    /// Gain on the capture bus the USB mic endpoint carries, in dB above unity.
    /// The digital tap has none of the codec ADC's input gain, which is why a
    /// take is quiet next to the old analogue capture: a velocity-127 hit lands
    /// at -16.7 dBFS, so roughly 11 dB buys a -6 dBFS recording. Raising the
    /// channel instead would raise the speakers with it, so recording gets its
    /// own knob. Percent would not fit -- 343 % is past a uint8_t.
    uint8_t usbAudioGainDb;
    uint8_t Kit;
    /// The Recorder puts its markers on the take rather than on its ends:
    /// START at the first transient, END where the sound stops
    /// (SliceMath::autoTrim). Kept here rather than in the app because a
    /// player sets it once and expects every take after it to arrive trimmed,
    /// reboots included.
    bool recorderAutoTrim;
    /// Settings -> MIDI -> Clock Source: which input may drive the MIDI clock,
    /// a MidiClock::Mode (0 Auto, 1 Internal, 2 USB, 3 MIDI In, 4 BLE). Global,
    /// not per kit: it describes the rig the device sits in, not a song.
    uint8_t midiClockSource;
    /// Settings -> MIDI -> Clock Fallback: index into MidiClock::kFallbackUs,
    /// how long an external clock may stay silent before the device runs its
    /// own (the last one is Never). 0 = 1 s, what the clock always did.
    uint8_t midiClockFallback;

private:
    static inline CrosspadSettings* instance = nullptr;

    CrosspadSettings() {
        keypad = KeypadSettings();
        stmRouting = STMRoutingSettings();
        esp32Routing = ESPRoutingSettings();
        wireless = WirelessSettings();
        vibration = VibrationSettings();
        imuMidi = ImuMidiSettings();
        LCDbrightness = 100;
        themeColorIndex = 0;
        perfStatsFlags = 0;
        RGBbrightness = 100;
        quickSettingsEnabled = true;
        launcherStyle = LauncherStyle::Pads;
        touchSensitivity = TouchSensitivity::Low;
        encoderAccel = EncoderAccel::Edit;
        AudioEngineEnabled = true;
        usbAudioEnabled = true;    // UAC2 by default; console/OTA need the CDC profile
        usbSerialGuard = true;     // a host must be allowed on the device before it gets CDC
        computerControl = true;    // the computer that shows this CrossPad may operate it too
        usbAudioPreset = 0;        // built-in microphones
        usbAudioGainDb = 0;        // unity; the bus is what the speakers get
        recorderAutoTrim = false;  // the ends, as the Recorder has always opened
        midiClockSource = 0;       // Auto: follow the USB host, else run its own clock
        midiClockFallback = 0;     // 1 s
        Kit = 0;
        masterFX = AudioSettings();
        previewAudio = AudioSettings();
        for (int i = 0; i < CROSSPAD_MAX_PADS; i++) {
            audio[i] = AudioSettings();
        }
    }
};

} // namespace crosspad
