// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <cstddef>
#include "crosspad/fw/Semver.hpp"

namespace crosspad {

class Stm32Status {
public:
    bool isDfuMode = false;
    // REG1:
    bool usbChargingBusy = false;
    bool batteryFault = false;
    bool usbStatus = false;
    std::atomic<bool> chargingStatus{false};
    bool usbFault = false;
    bool imuInt1 = false;
    bool sdDetected = false;
    // REG2:
    bool encoderDirection = false;
    bool isAnyPressed = false;
    bool powerOffRequested = false;
    bool halfInactive = false;
    bool midiTxType = false;
    bool stmPcCommunication = false;
    bool reserved = false;
    // Voltages
    uint16_t VUSB_STM = 0;
    uint16_t VUSB_ESP = 0;
    uint16_t VBAT = 0;

    void SetStm32Status(uint8_t reg1, uint8_t reg2) {
        isDfuMode = false;
        usbChargingBusy = (reg1 & 0x01);
        batteryFault = (reg1 & 0x02);
        usbStatus = (reg1 & 0x04);
        chargingStatus = (reg1 & 0x08);
        usbFault = (reg1 & 0x10);
        imuInt1 = (reg1 & 0x20);
        sdDetected = (reg1 & 0x40);
        encoderDirection = (reg2 & 0x01);
        isAnyPressed = (reg2 & 0x02);
        powerOffRequested = (reg2 & 0x04);
        halfInactive = (reg2 & 0x08);
        midiTxType = (reg2 & 0x10);
        stmPcCommunication = (reg2 & 0x20);
        reserved = (reg2 & 0x40);
    }

    /**
     * Unpack three 14-bit voltage values from 7-bit SysEx pairs.
     * @param sysexData pointer to array[3] of the VOLTAGES_MV message
     *        (6 bytes: VUSB_STM_H, VUSB_STM_L, VUSB_ESP_H, VUSB_ESP_L, VBAT_H, VBAT_L)
     */
    void unpackVoltages(const uint8_t* sysexData) {
        VUSB_STM = ((sysexData[0] & 0x7F) << 7) | (sysexData[1] & 0x7F);
        VUSB_ESP = ((sysexData[2] & 0x7F) << 7) | (sysexData[3] & 0x7F);
        VBAT     = ((sysexData[4] & 0x7F) << 7) | (sysexData[5] & 0x7F);
    }

    /**
     * Battery percentage using piecewise-linear approximation of a typical
     * single-cell Li-Ion/LiPo discharge curve (no-load / light-load).
     * Returns -1 if voltage is below 3200 mV (no battery, or fully discharged).
     *
     * Curve points (mV → %):
     *   3300→0, 3500→5, 3600→10, 3670→20, 3710→30, 3750→40,
     *   3790→50, 3830→60, 3870→70, 3950→80, 4050→90, 4200→100
     */
    static int8_t calculateBatteryPct(uint16_t vbat_mv) {
        if (vbat_mv < 3200) return -1;

        struct Point { uint16_t mv; uint8_t pct; };
        static constexpr Point curve[] = {
            {3300,   0}, {3500,   5}, {3600,  10}, {3670,  20},
            {3710,  30}, {3750,  40}, {3790,  50}, {3830,  60},
            {3870,  70}, {3950,  80}, {4050,  90}, {4200, 100},
        };
        static constexpr size_t N = sizeof(curve) / sizeof(curve[0]);

        if (vbat_mv <= curve[0].mv) return 0;
        if (vbat_mv >= curve[N - 1].mv) return 100;

        for (size_t i = 1; i < N; ++i) {
            if (vbat_mv <= curve[i].mv) {
                int dv = curve[i].mv - curve[i - 1].mv;
                int dp = curve[i].pct - curve[i - 1].pct;
                int pct = curve[i - 1].pct +
                          (vbat_mv - curve[i - 1].mv) * dp / dv;
                return static_cast<int8_t>(pct);
            }
        }
        return 100;
    }
};

class CrosspadStatus {
public:
    enum CurrentGUI {
        GUI_WELCOME,
        GUI_MAIN,
        GUI_SETTINGS,
        GUI_SAMPLER,
        GUI_MASTERING,
        GUI_DFU,
        GUI_USER_APP,
    };

    Stm32Status stm32;

    CurrentGUI currentGUI = GUI_WELCOME;
    bool isGuiInitialised = false;
    bool isGuiStoped = false;
    bool isStatusBarOpened = false;
    bool isQuickSettingsOpened = false;
    uint8_t cpu0Usage = 0;
    uint8_t cpu1Usage = 0;
    /// Radio up: advertising, scanning or connected. The status bar shows the
    /// Bluetooth glyph dimmed for this and solid once a peer is on the other
    /// end, so "on but nobody there" is visible rather than indistinguishable
    /// from "off".
    bool bluetoothActive = false;
    bool bluetoothConnected = false;
    bool wifiConnected = false;
    /// The platform's WiFi link (crosspad::WifiLinkState) and the last RSSI
    /// it read while up. wifiConnected stays the "up" shorthand older readers use.
    uint8_t wifiState = 0;
    int8_t wifiRssi = 0;
    bool sdCardDetected = false;
    bool imuDetected = false;
    /// SoC 0..100; negative = no battery fitted.
    std::atomic<int8_t> batteryPct{0};
    /// Running on the battery with the cell nearly empty. The STM turns the
    /// unit off by itself shortly after (VBAT < 3.25 V for 30 s).
    std::atomic<bool> batteryLow{false};

    /// What a host companion (a DAW script's worker, a browser tab) last
    /// reported through the HOST_INFO companion verb. hostSeenUs is IClock
    /// time of that report, 0 = never.
    int64_t hostSeenUs = 0;
    uint8_t hostCpuPct = 0;
    uint32_t hostRamUsedMb = 0;
    uint32_t hostRamTotalMb = 0;
    /// DAWs the host can start and DAWs it sees running, as bitmasks indexed
    /// by the DAW protocol's daw_id (HOST_INFO `daws=`). 0 from a host that
    /// cannot launch anything.
    uint8_t hostDawsInstalled = 0;
    uint8_t hostDawsRunning = 0;
    /// Newest firmware a host reported (FW_LATEST, persisted by the platform so
    /// it survives a reset with no host attached) and whether it is newer than
    /// the running one.
    char fwLatest[kFwVersionMax] = {};
    bool fwUpdateAvailable = false;

    /// Three missed reports of a host that sends one every 2 s.
    static constexpr int64_t kHostAliveUs = 6000000;
    bool hostAlive(int64_t nowUs) const {
        return hostSeenUs != 0 && nowUs - hostSeenUs < kHostAliveUs;
    }

    void* CurrentApp = nullptr;
    void* PreviousApp = nullptr;

    bool isSamplerPlaying = false;
    bool isSequencerEnabled = false;
    uint8_t keyOffset = 36; // C2 MIDI
    bool audioEngineStarted = false;
    bool samplerLoaded = false;
    bool keypadDirty = false;

    /// Returns false if transition is blocked (e.g. DFU mode).
    /// Platform code should handle blocking behavior.
    bool SetCurrentGUI(CurrentGUI gui) {
        if (currentGUI == GUI_DFU || gui == GUI_WELCOME) {
            return false;
        }
        currentGUI = gui;
        return true;
    }
};

} // namespace crosspad
