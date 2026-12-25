// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "crosspad/midi/IMidiOutput.hpp"

namespace crosspad {

/**
 * @brief An IMidiOutput over a wire several threads write to.
 *
 * Each channel message is put together here and handed to write() in one
 * call, so a transport whose writes are atomic never sends one thread's bytes
 * inside another's message.
 */
class WholeMessageMidiOutput : public IMidiOutput {
public:
    void sendNoteOn(uint8_t note, uint8_t channel) override { sendNoteOn(note, 127, channel); }
    void sendNoteOff(uint8_t note, uint8_t channel) override { sendNoteOff(note, 0, channel); }
    void sendNoteOn(uint8_t note, uint8_t velocity, uint8_t channel) override { send(0x90, channel, note, velocity); }
    void sendNoteOff(uint8_t note, uint8_t velocity, uint8_t channel) override { send(0x80, channel, note, velocity); }
    void sendControlChange(uint8_t controller, uint8_t value, uint8_t channel) override {
        send(0xB0, channel, controller, value);
    }
    void sendAftertouch(uint8_t note, uint8_t pressure, uint8_t channel) override { send(0xA0, channel, note, pressure); }
    void sendProgramChange(uint8_t program, uint8_t channel) override { send(0xC0, channel, program, 0, 2); }
    void sendPitchBend(int16_t value, uint8_t channel) override {
        const unsigned v = static_cast<unsigned>(value + 8192);
        send(0xE0, channel, v & 0x7F, (v >> 7) & 0x7F);
    }

protected:
    /// One whole message, @p len bytes, from any thread.
    virtual void write(const uint8_t* message, size_t len) = 0;

private:
    void send(uint8_t status, uint8_t channel, unsigned a, unsigned b, size_t len = 3) {
        const uint8_t m[3] = {static_cast<uint8_t>(status | (channel & 0x0F)), static_cast<uint8_t>(a & 0x7F),
                              static_cast<uint8_t>(b & 0x7F)};
        write(m, len);
    }
};

} // namespace crosspad
