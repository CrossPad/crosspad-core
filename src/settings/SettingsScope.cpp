// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/settings/SettingsScope.hpp"

namespace crosspad {

SharedSettingsSnapshot captureSharedSettings(const CrosspadSettings& s) {
    return { s.stm, s.LCDbrightness, s.usbAudioEnabled, s.usbSerialGuard, s.computerControl,
             s.wireless.enableBLE, s.audioEngine.sampleRate,
             s.midiClockSource, s.midiClockFallback };
}

void restoreSharedSettings(CrosspadSettings& s, const SharedSettingsSnapshot& snap) {
    s.stm = snap.stm;
    s.LCDbrightness = snap.LCDbrightness;
    s.usbAudioEnabled = snap.usbAudioEnabled;
    s.usbSerialGuard = snap.usbSerialGuard;
    s.computerControl = snap.computerControl;
    s.wireless.enableBLE = snap.enableBLE;
    s.audioEngine.sampleRate = snap.sampleRate;
    s.midiClockSource = snap.midiClockSource;
    s.midiClockFallback = snap.midiClockFallback;
}

SettingsIoResult settingsImportPerFirmware(CrosspadSettings& s, const char* path) {
    SharedSettingsSnapshot snap = captureSharedSettings(s);
    SettingsIoResult res = settingsImportAll(s, path);
    if (res.ok) restoreSharedSettings(s, snap);
    return res;
}

} // namespace crosspad
