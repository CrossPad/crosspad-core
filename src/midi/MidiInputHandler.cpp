// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/midi/MidiInputHandler.hpp"
#include "crosspad/pad/PadManager.hpp"
#include "crosspad/event/IEventBus.hpp"
#include "crosspad/settings/CrosspadSettings.hpp"

namespace crosspad {

static thread_local MidiPort t_port = MidiPort::None;

MidiPortScope::MidiPortScope(MidiPort port) : outer_(t_port) { t_port = port; }
MidiPortScope::~MidiPortScope() { t_port = outer_; }
MidiPort MidiPortScope::current() { return t_port; }

static uint16_t sounding(uint8_t note, uint8_t channel) {
    return static_cast<uint16_t>(0x8000 | (channel & 0x0F) << 8 | (note & 0x7F));
}

void MidiInputHandler::init(PadManager& padManager, IEventBus& eventBus,
                             CrosspadSettings* settings) {
    padManager_ = &padManager;
    eventBus_   = &eventBus;
    settings_   = settings;
}

void MidiInputHandler::setStm32Output(IMidiOutput* output) { stm32Output_ = output; }
void MidiInputHandler::setUsbOutput(IMidiOutput* output)   { usbOutput_ = output; }
void MidiInputHandler::setBleOutput(IMidiOutput* output)   { bleOutput_ = output; }

IMidiOutput* MidiInputHandler::to(MidiPort port) const {
    if (port == MidiPortScope::current()) return nullptr;
    switch (port) {
        case MidiPort::Stm32: return stm32Output_;
        case MidiPort::Usb:   return usbOutput_;
        case MidiPort::Ble:   return bleOutput_;
        default:              return nullptr;
    }
}

IMidiOutput* MidiInputHandler::stm32Forward() const {
    return settings_ && settings_->esp32Routing.BLE2Midi ? to(MidiPort::Stm32) : nullptr;
}

IMidiOutput* MidiInputHandler::bleForward() const {
    return settings_ && settings_->esp32Routing.Midi2BLE ? to(MidiPort::Ble) : nullptr;
}

// ── External MIDI input (BLE / USB host) ─────────────────────────────────

void MidiInputHandler::handleNoteOn(uint8_t channel, uint8_t note, uint8_t velocity) {
    padManager_->handleMidiNoteOn(channel, note, velocity);
    eventBus_->postNoteOn(channel, note, velocity, EventSource::MidiInput);

    if (IMidiOutput* out = stm32Forward())
        out->sendNoteOn(note, velocity, channel);
}

void MidiInputHandler::handleNoteOff(uint8_t channel, uint8_t note, uint8_t velocity) {
    padManager_->handleMidiNoteOff(channel, note);
    eventBus_->postNoteOff(channel, note, velocity, EventSource::MidiInput);

    if (IMidiOutput* out = stm32Forward())
        out->sendNoteOff(note, velocity, channel);
}

void MidiInputHandler::handleControlChange(uint8_t channel, uint8_t controller, uint8_t value) {
    if (IMidiOutput* out = stm32Forward())
        out->sendControlChange(controller, value, channel);
}

void MidiInputHandler::handleAftertouch(uint8_t channel, uint8_t note, uint8_t pressure) {
    padManager_->handleMidiAftertouch(channel, note, pressure);
}

// ── Audio-routed MIDI input (STM32 UART / USB MIDI in) ──────────────────

void MidiInputHandler::handleSampleNoteOn(uint8_t channel, uint8_t note, uint8_t velocity) {
    // Pad state/LED dispatch happens in the platform MIDI callbacks via
    // stm32NoteToPad() + PadManager::notifyNoteOn — getPadForMidiNote()
    // corrupts under sampler kit configs, so it must not be used here.
    eventBus_->postNoteOn(channel, note, velocity, EventSource::MidiInput);
    padManager_->handleSamplePlay(note, true);

    if (IMidiOutput* out = bleForward())
        out->sendNoteOn(note, velocity, channel);
}

void MidiInputHandler::handleSampleNoteOff(uint8_t channel, uint8_t note, uint8_t velocity) {
    // Symmetric with handleSampleNoteOn — mapping owned by platform callbacks.
    eventBus_->postNoteOff(channel, note, velocity, EventSource::MidiInput);
    padManager_->handleSamplePlay(note, false);

    if (IMidiOutput* out = bleForward())
        out->sendNoteOff(note, velocity, channel);
}

void MidiInputHandler::handleSampleControlChange(uint8_t channel, uint8_t controller, uint8_t value) {
    if (IMidiOutput* out = bleForward())
        out->sendControlChange(controller, value, channel);
}

void MidiInputHandler::handleSampleAftertouch(uint8_t channel, uint8_t note, uint8_t pressure) {
    // Mapping owned by platform callbacks (stm32NoteToPad + notifyPadPressure).
    if (IMidiOutput* out = bleForward())
        out->sendAftertouch(note, pressure, channel);
}

void MidiInputHandler::beginPadPress(uint8_t pad) {
    if (pad < 16) bleNote_[pad].store(0, std::memory_order_relaxed);
}

void MidiInputHandler::handlePadPressure(uint8_t pad, uint8_t pressure) {
    if (pad >= 16) return;
    const uint16_t hit = bleNote_[pad].load(std::memory_order_relaxed);
    if (!hit) return;
    if (IMidiOutput* out = bleForward())
        out->sendAftertouch(hit & 0x7F, pressure, (hit >> 8) & 0x0F);
}

void MidiInputHandler::handleSamplePitchBend(uint8_t channel, int16_t value) {
    if (IMidiOutput* out = bleForward())
        out->sendPitchBend(value, channel);
}

void MidiInputHandler::handleSampleProgramChange(uint8_t channel, uint8_t program) {
    if (IMidiOutput* out = bleForward())
        out->sendProgramChange(program, channel);
}

// ── IMidiOutput (pad output routing via keypad settings) ─────────────────

void MidiInputHandler::sendNoteOn(uint8_t note, uint8_t channel) {
    sendNoteOn(note, 127, channel);
}

void MidiInputHandler::sendNoteOff(uint8_t note, uint8_t channel) {
    sendNoteOff(note, 0, channel);
}

void MidiInputHandler::sendSysEx(const uint8_t* frame, size_t len) {
    if (usbOutput_) usbOutput_->sendSysEx(frame, len);
    if (bleOutput_) bleOutput_->sendSysEx(frame, len);
}

template <class Send>
void MidiInputHandler::toKeypadPorts(Send send) {
    if (!settings_) return;
    const KeypadSettings& keypad = settings_->keypad;
    const struct { bool on; MidiPort port; } ports[] = {
        {keypad.send2STM, MidiPort::Stm32}, {keypad.send2USB, MidiPort::Usb}, {keypad.send2BLE, MidiPort::Ble}};
    for (const auto& p : ports)
        if (p.on)
            if (IMidiOutput* out = to(p.port)) send(*out);
}

void MidiInputHandler::sendNoteOn(uint8_t note, uint8_t velocity, uint8_t channel) {
    const uint8_t pad = padManager_ ? padManager_->fingerPadInHand() : 0xFF;
    if (pad < 16 && settings_)
        bleNote_[pad].store(settings_->keypad.send2BLE ? sounding(note, channel) : 0, std::memory_order_relaxed);
    toKeypadPorts([=](IMidiOutput& out) { out.sendNoteOn(note, velocity, channel); });
}

void MidiInputHandler::sendNoteOff(uint8_t note, uint8_t velocity, uint8_t channel) {
    const uint8_t pad = padManager_ ? padManager_->fingerPadInHand() : 0xFF;
    if (pad < 16) {
        uint16_t was = sounding(note, channel);
        bleNote_[pad].compare_exchange_strong(was, 0, std::memory_order_relaxed);
    }
    toKeypadPorts([=](IMidiOutput& out) { out.sendNoteOff(note, velocity, channel); });
}

void MidiInputHandler::sendControlChange(uint8_t controller, uint8_t value, uint8_t channel) {
    toKeypadPorts([=](IMidiOutput& out) { out.sendControlChange(controller, value, channel); });
}

void MidiInputHandler::sendAftertouch(uint8_t note, uint8_t pressure, uint8_t channel) {
    toKeypadPorts([=](IMidiOutput& out) { out.sendAftertouch(note, pressure, channel); });
}

void MidiInputHandler::sendProgramChange(uint8_t program, uint8_t channel) {
    toKeypadPorts([=](IMidiOutput& out) { out.sendProgramChange(program, channel); });
}

void MidiInputHandler::sendPitchBend(int16_t value, uint8_t channel) {
    toKeypadPorts([=](IMidiOutput& out) { out.sendPitchBend(value, channel); });
}

} // namespace crosspad
