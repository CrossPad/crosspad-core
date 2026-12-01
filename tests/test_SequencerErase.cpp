// SPDX-License-Identifier: GPL-3.0-or-later
// CLEAR in the Sequencer: SequencerController::eraseSeq() over the real
// PatternSequencer, called the way the app's button calls it
// (eraseSeq(getActiveScene())).
#include <catch2/catch_test_macros.hpp>
#include "crosspad/sequencer/PatternSequencer.hpp"
#include "crosspad/sequencer/SequencerController.hpp"

using namespace crosspad;

namespace {

struct Rig {
    MetronomeNode clock;
    PatternSequencer seq;
    SequencerController ctrl;

    /// A kit with every scene slot in use, scene s holding s + 1 notes.
    Rig() {
        clock.onPrepare(256, 48000);
        clock.setBpm(120.0f);
        seq.attach(&clock);
        seq.resetScenes();
        ctrl.init(seq);
        while (seq.sceneCount() < PatternSequencer::kNumSequences) REQUIRE(seq.addScene());
        for (uint8_t s = 0; s < PatternSequencer::kNumSequences; ++s)
            for (uint8_t n = 0; n <= s; ++n)
                REQUIRE(seq.addEventTicks(s, (uint32_t)n * PatternSequencer::kPpq, n, 100));
    }

    bool holdsItsNotes(uint8_t s) const { return seq.eventCount(s) == (uint16_t)(s + 1); }
};

} // namespace

TEST_CASE("sequencer erase: CLEAR empties the scene on screen and no other", "[seq][erase]") {
    for (uint8_t scene = 0; scene < PatternSequencer::kNumSequences; ++scene) {
        Rig r;
        r.ctrl.selectScene(scene);
        REQUIRE(r.ctrl.getActiveScene() == scene);

        r.ctrl.eraseSeq((int8_t)r.ctrl.getActiveScene());

        INFO("cleared scene " << (int)scene + 1);
        CHECK(r.seq.eventCount(scene) == 0);
        for (uint8_t other = 0; other < PatternSequencer::kNumSequences; ++other) {
            if (other == scene) continue;
            INFO("scene " << (int)other + 1);
            CHECK(r.holdsItsNotes(other));
        }
    }
}

TEST_CASE("sequencer erase: only a negative index means every scene", "[seq][erase]") {
    Rig r;
    /* An index the engine has no scene for clears nothing: "all" is never a
     * fallback for a number out of range. */
    r.ctrl.eraseSeq((int8_t)PatternSequencer::kNumSequences);
    r.ctrl.eraseSeq(127);
    for (uint8_t s = 0; s < PatternSequencer::kNumSequences; ++s) {
        INFO("scene " << (int)s + 1);
        CHECK(r.holdsItsNotes(s));
    }

    r.ctrl.eraseSeq();
    for (uint8_t s = 0; s < PatternSequencer::kNumSequences; ++s) {
        INFO("scene " << (int)s + 1);
        CHECK(r.seq.eventCount(s) == 0);
    }
}
