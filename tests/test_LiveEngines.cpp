// SPDX-License-Identifier: GPL-3.0-or-later
// The engines of a computer that shows a CrossPad.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "song_engine_rig.hpp"
#include "song_fakes.hpp"

#include "crosspad/live/LiveSampleTools.hpp"
#include "crosspad/live/LiveSequencer.hpp"
#include "crosspad/live/LiveSongEngine.hpp"
#include "crosspad/live/ReadOnly.hpp"
#include "crosspad/live/StateFeed.hpp"
#include "crosspad/sequencer/SequenceStore.hpp"

#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>

using namespace crosspad;
using Catch::Approx;

namespace {
struct Board {
    live::StateFeed feed;
    live::BoardModel model;
    uint32_t ms = 1000;
    live::Transport t;
    live::Song s{"one", (uint8_t)SongOpState::Ready, 1};
    live::Work w;
    void say()
    {
        feed.put(t, ms); feed.put(s, 0); feed.put(live::Kit{}, 0); feed.put(w, 0);
        feed.put(live::Leds{}, 0); feed.put(live::Meters{}, 0); feed.put(live::Device{}, 0);
        uint8_t b[live::kMaxFrame];
        ms += 1000;
        while (const size_t n = feed.next(b, ms)) REQUIRE(model.apply(b, n));
    }
};

std::string text(const std::string& file)
{
    std::ifstream f(std::string(CROSSPAD_CORE_DIR) + "/" + file);
    std::stringstream s; s << f.rdbuf();
    return s.str();
}

/// The names a header declares virtual, or overrides.
std::set<std::string> names(const std::string& src, const std::regex& what)
{
    std::set<std::string> out;
    for (std::sregex_iterator i(src.begin(), src.end(), what), e; i != e; ++i) out.insert((*i)[1]);
    return out;
}

void coversAll(const char* iface, const char* passive)
{
    const auto asked = names(text(iface), std::regex(R"(virtual [^;{(~]*?(\w+)\()"));
    const std::string have = text(passive);
    REQUIRE(asked.size() > 10);
    for (const auto& n : asked) {
        INFO(passive << " leaves " << n << "() to the interface's default");
        CHECK(std::regex_search(have, std::regex("\\b" + n + R"(\([^;{]*\)[^;{]*override)")));
    }
}

std::map<std::string, std::string> contents(const fs::path& root)
{
    std::map<std::string, std::string> out;
    for (const auto& e : fs::recursive_directory_iterator(root)) {
        std::string body = "<dir>";
        if (e.is_regular_file()) {
            std::ifstream f(e.path(), std::ios::binary);
            std::stringstream s; s << f.rdbuf();
            body = s.str();
        }
        out[e.path().string()] = body;
    }
    return out;
}

struct ReadOnlyScope {
    ReadOnlyScope() { live::setCardReadOnly(true); }
    ~ReadOnlyScope() { live::setCardReadOnly(false); }
};
} // namespace

TEST_CASE("live: no call of an engine is forgotten in its passive one", "[live]")
{
    coversAll("include/crosspad/song/ISongEngine.hpp", "include/crosspad/live/LiveSongEngine.hpp");
    coversAll("include/crosspad/sequencer/ISequencerEngine.hpp", "include/crosspad/live/LiveSequencer.hpp");
    coversAll("include/crosspad/sampletools/ISampleTools.hpp", "include/crosspad/live/LiveSampleTools.hpp");
}

TEST_CASE("live: the song plays and freezes as the CrossPad says", "[live]")
{
    Board b;
    test::FakeSongEngine inner;
    live::LiveSongEngine e(inner, b.model);

    inner.isPlaying = true;
    CHECK(e.playing());                     // no state channel: the engine's own
    b.t.playing = false;
    b.say();
    CHECK_FALSE(e.playing());

    b.t.playing = true; b.t.bars = 3.5;
    b.w.bounce = (uint8_t)BounceState::Running; b.w.bouncePct = 40; b.w.freeze[2] = (uint8_t)FreezeState::Freezing;
    b.w.subject = "/SONGS/one/clips/a.wav";
    b.say();
    CHECK(e.playing());
    CHECK(e.positionBars() == Approx(3.5));
    CHECK(e.freezeState(2) == FreezeState::Freezing);
    CHECK(e.freezeState(9) == FreezeState::None);
    CHECK(e.bounceStatus().framesDone * 100 / e.bounceStatus().framesTotal == 40);

    CHECK(e.play(0));                       // asked for by the replayed finger
    CHECK(e.freezeTrack(0));
}

TEST_CASE("live: the CrossPad's song is opened here, once", "[live]")
{
    Board b;
    test::FakeSongEngine inner;
    live::LiveSongEngine e(inner, b.model);
    CHECK_FALSE(e.follow());
    b.say();
    CHECK(e.follow());
    CHECK(inner.song().name == "one");
    CHECK_FALSE(e.follow());
    CHECK(e.requestOpen("two"));            // the replayed finger's: waits for the CrossPad's word
    CHECK(inner.song().name == "one");
    b.s = {"two", (uint8_t)SongOpState::Ready, 2};
    b.say();
    CHECK(e.follow());
    CHECK(inner.song().name == "two");
}

TEST_CASE("live: work asked for is busy until the CrossPad reports, not for ever", "[live]")
{
    Board b;
    test::FakeSongEngine inner;
    live::LiveSongEngine e(inner, b.model);
    b.say();
    CHECK(e.requestExportWav());
    CHECK(e.editState() == SongOpState::Busy);
    b.w.edit = (uint8_t)SongOpState::Failed; b.w.result = "card full";
    b.say();
    CHECK(e.editState() == SongOpState::Failed);
    CHECK(e.requestExportWav());
    CHECK(waitFor([&] { return e.editState() == SongOpState::Failed; }));
}

TEST_CASE("live: the pattern stands where the CrossPad's does", "[live]")
{
    Board b;
    MetronomeNode clock;
    PatternSequencer seq;
    seq.attach(&clock);
    live::LiveSequencer e(seq, b.model);
    SequencerController ctl;
    ctl.init(e);
    b.t.seqMode = (uint8_t)SequencerMode::Overdub; b.t.seqState = (uint8_t)SequencerState::Running;
    b.t.bpm = 100; b.t.sceneBars = 1; b.t.progress = 0.26f;
    b.say();
    e.follow(ctl, 0);
    CHECK(ctl.getState() == SequencerState::Running);
    CHECK(ctl.getMode() == SequencerMode::Overdub);
    e.follow(ctl, 500);
    CHECK(e.getClickBpm() == Approx(100));
    CHECK(e.getClickPos() == 1);

    const uint16_t before = e.sceneEventCount(0);
    e.played(3, 100);
    e.played(3, 100);                       // the same line of the grid
    REQUIRE(e.sceneEventCount(0) == before + 1);

    b.t.seqState = (uint8_t)SequencerState::Idle; b.t.seqMode = 0;
    b.say();
    e.follow(ctl, 600);
    CHECK(ctl.getState() == SequencerState::Idle);
    e.played(4, 100);
    CHECK(e.sceneEventCount(0) == before + 1);
}

TEST_CASE("live: the pattern's hits light the pads as the position passes them", "[live]")
{
    static std::vector<int> hits;          // pad + 1 down, -(pad + 1) up
    hits.clear();
    Board b;
    MetronomeNode clock;
    PatternSequencer seq;
    seq.attach(&clock);
    live::LiveSequencer e(seq, b.model);
    SequencerController ctl;
    ctl.init(e);
    e.setSink([](uint8_t pad, uint8_t, bool on) { hits.push_back(on ? pad + 1 : -(pad + 1)); });
    seq.setSceneBars(0, 1);
    const uint32_t beat = SequencerLimits::PPQ;
    REQUIRE(seq.addSceneNote(0, 0, 2, 100, 0) >= 0);
    REQUIRE(seq.addSceneNote(0, beat * 2, 5, 100, beat) >= 0);
    REQUIRE(seq.addSceneNote(0, beat * 3, 7, 100, 0) >= 0);
    seq.setPadMuted(7, true);
    const auto at = [&](float progress) {
        b.t.seqMode = (uint8_t)SequencerMode::Playback; b.t.seqState = (uint8_t)SequencerState::Running;
        b.t.sceneBars = 1; b.t.progress = progress;
        b.say();
        e.follow(ctl, 0);
    };
    at(0.0f);
    CHECK(hits == std::vector<int>{3});
    at(0.3f);
    CHECK(hits == std::vector<int>{3, -3});
    at(0.55f);
    CHECK(hits == std::vector<int>{3, -3, 6});
    at(0.54f);                             // put right by a little: not again
    CHECK(hits.size() == 3);
    at(0.99f);
    CHECK(hits == std::vector<int>{3, -3, 6, -6});
    at(0.05f);                             // round
    CHECK(hits.back() == 3);
    b.t.seqState = 0; b.t.seqMode = 0;
    b.say();
    e.follow(ctl, 0);
    CHECK(hits.back() == -3);
}

TEST_CASE("live: a waveform is shown before its sample has come", "[live]")
{
    Rig rig;
    REQUIRE(rig.open("one"));
    const fs::path wav = rig.clipsDir("one") / "a.wav", away = fs::path(rig.platform.root) / "away.wav";
    writeClip(wav.string(), 5000, 16384);
    ClipPeaks peaks;
    REQUIRE(waitFor([&] { return rig.engine->clipPeaks("a.wav", peaks); }));   // beside the song now
    fs::rename(wav, away);
    REQUIRE(rig.open("other"));
    (void)rig.engine->clipPeaks("x.wav", peaks);

    ReadOnlyScope ro;
    REQUIRE(rig.engine->requestOpen("one"));
    REQUIRE(waitFor([&] { return rig.engine->openState() == SongOpState::Ready && rig.engine->song().name == "one"; }));
    REQUIRE(waitFor([&] { return rig.engine->clipPeaks("a.wav", peaks); }));
    CHECK(peaks.values->size() == 5);
    CHECK_FALSE(peaks.missing);

    /* One with neither is missing, until it comes. */
    REQUIRE(waitFor([&] { return rig.engine->clipPeaks("b.wav", peaks); }));
    CHECK(peaks.missing);
    fs::rename(away, rig.clipsDir("one") / "b.wav");
    rig.engine->clipsCame();
    REQUIRE(waitFor([&] { return rig.engine->clipPeaks("b.wav", peaks); }));
    CHECK_FALSE(peaks.missing);
    CHECK(peaks.values->size() == 5);
}

TEST_CASE("live: a read-only card stays as it is, whatever is edited", "[live]")
{
    Rig rig;
    REQUIRE(rig.open("one"));
    writeClip((rig.clipsDir("one") / "a.wav").string(), 44100, 1000);
    rig.engine->commit();
    REQUIRE(waitFor([&] { return fs::exists(fs::path(rig.platform.root) / "one" / "song.json"); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const auto before = contents(rig.platform.root);
    const std::string current = rig.platform.current;

    ReadOnlyScope ro;
    {
        std::lock_guard<std::recursive_mutex> l(rig.engine->songMutex());
        rig.engine->song().bpm = 77.0f;
    }
    rig.engine->commit();
    ClipPeaks peaks;
    waitFor([&] { return rig.engine->clipPeaks("a.wav", peaks); }, 500);
    REQUIRE(rig.engine->requestOpen("not there"));
    REQUIRE(waitFor([&] { return rig.engine->openState() == SongOpState::Ready && rig.engine->song().name == "not there"; }));
    CHECK(rig.engine->song().bpm != 77.0f);   // empty here, and made nowhere
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    CHECK(contents(rig.platform.root) == before);
    CHECK(rig.platform.current == current);
}
