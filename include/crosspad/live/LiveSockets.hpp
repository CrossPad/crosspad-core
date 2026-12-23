// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file LiveSockets.hpp
 * @brief The jacks, speakers and microphones of the CrossPad a computer shows.
 *
 * What the Mixer, the drawer and Settings ask of PlatformServices, answered
 * from the state channel. What a replayed input sets here holds until the
 * CrossPad says otherwise, a moment later: a fader being dragged does not jump
 * back to where it was when the last state left.
 */

#include "crosspad/audio/IInputGain.hpp"
#include "crosspad/audio/IInputPairs.hpp"
#include "crosspad/audio/IOutputLevels.hpp"
#include "crosspad/live/BoardModel.hpp"

namespace crosspad::live {

class LiveSockets {
public:
    explicit LiveSockets(const BoardModel& board) : b_(board) {}

    /// The UI's thread, @p nowMs a steady clock: the CrossPad's values in, and its services registered in
    /// place of this computer's -- none where it has none. True when it has other sockets than before.
    bool follow(uint32_t nowMs);

private:
    struct Levels final : IOutputLevels {
        LiveSockets& o;
        explicit Levels(LiveSockets& owner) : o(owner) {}
        int         outputs() const override { return o.s_.outputs; }
        const char* name(int i) const override { return valid(i) ? o.s_.out[i].name.c_str() : ""; }
        const char* mixerOutput(int i) const override { return valid(i) ? o.s_.out[i].bus.c_str() : ""; }
        int         level(int i) const override { return valid(i) ? o.s_.out[i].level : 0; }
        bool        setLevel(int i, int level) override;
        bool        muted(int i) const override { return valid(i) && o.s_.out[i].muted; }
        bool        setMuted(int i, bool muted) override;
        bool        valid(int i) const { return i >= 0 && i < o.s_.outputs; }
    };
    struct Gain final : IInputGain {
        LiveSockets& o;
        explicit Gain(LiveSockets& owner) : o(owner) {}
        int         inputs() const override { return o.s_.inputs; }
        const char* channelName(int i) const override { return valid(i) ? o.s_.in[i].channel.c_str() : ""; }
        float       gainDb(int i) const override { return valid(i) ? o.s_.in[i].gain * stepDb() : 0.0f; }
        bool        setGainDb(int i, float db) override;
        float       maxDb() const override { return o.s_.maxDb; }
        float       stepDb() const override { return o.s_.stepDb; }
        float       minDbOf(int i) const override { return valid(i) ? o.s_.in[i].min * stepDb() : 0.0f; }
        float       maxDbOf(int i) const override { return valid(i) ? o.s_.in[i].max * stepDb() : maxDb(); }
        int         sources(int i) const override { return valid(i) ? o.s_.in[i].sources : 0; }
        const char* sourceName(int i, int k) const override { return k >= 0 && k < sources(i) ? o.s_.in[i].sourceName[k].c_str() : ""; }
        int         source(int i) const override { return valid(i) ? o.s_.in[i].source : 0; }
        bool        setSource(int i, int k) override;
        bool        valid(int i) const { return i >= 0 && i < o.s_.inputs; }
    };
    struct Pairs final : IInputPairs {
        LiveSockets& o;
        explicit Pairs(LiveSockets& owner) : o(owner) {}
        int         pairs() const override { return o.s_.pairs; }
        const char* pairName(int i) const override { return i >= 0 && i < pairs() ? o.s_.pairName[i].c_str() : ""; }
        int         pair() const override { return o.s_.pair; }
        bool        setPair(int i) override;       ///< what it connects comes back with the state
        bool        isConnected(const char* channelName) const override;
        const char* inputOn(int codec) const override;
    };

    bool touched() { touched_ = true; return true; }

    const BoardModel& b_;
    Sockets  s_;
    Levels   levels_{*this};
    Gain     gain_{*this};
    Pairs    pairs_{*this};
    uint32_t seen_ = 0, setAt_ = 0;
    bool     touched_ = false;         ///< set here since the last look
};

} // namespace crosspad::live
