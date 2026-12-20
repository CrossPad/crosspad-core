// SPDX-License-Identifier: GPL-3.0-or-later
// SongEngine playing the sequences: live mode from the pads, song mode from
// the song's order.
#include <catch2/catch_test_macros.hpp>
#include "song_engine_rig.hpp"

#include <cmath>

namespace {

constexpr uint32_t kSpb = kRate * 2;   // 120 BPM, 4/4

/// Sequence 0 = bars 0..3, a clip at half scale; sequence 1 = bars 4..5, a
/// clip at a quarter. Levels tell them apart.
void twoSeqs(Rig& r, SeqLaunch launch = SeqLaunch::Bar)
{
    REQUIRE(r.open("Seqs"));
    writeClip((r.clipsDir("Seqs") / "a.wav").string(), kSpb * 4, 16384);
    writeClip((r.clipsDir("Seqs") / "b.wav").string(), kSpb * 2, 8192);
    {
        std::lock_guard<std::recursive_mutex> l(r.engine->songMutex());
        AudioSong& s = r.engine->song();
        s.bpm = 120.0f;
        s.addAudioTrack(0);
        s.seqLastBars = 4;
        REQUIRE(s.seqCreate(0));
        s.seqLastBars = 2;
        REQUIRE(s.seqCreate(1));
        s.addClip(0, {"a.wav", 0, 4});
        s.addClip(0, {"b.wav", 4, 2});
        s.seqs[0].launch = launch;
        s.seqs[1].launch = launch;
    }
    r.engine->commit();
}

/// Renders and keeps the left channel of every frame since the song's first
/// sound, until @p frames are kept or @p until says stop.
struct Tape {
    Rig& r;
    std::vector<float> left;
    bool started = false;
    std::vector<float> out = std::vector<float>(kBlock * 2), bus = std::vector<float>(kBlock * 2, 0.0f);

    void run(size_t frames) {
        const size_t want = left.size() + frames;
        for (int guard = 0; guard < 200000 && left.size() < want; ++guard) {
            r.block(out, bus);
            for (uint32_t i = 0; i < kBlock; ++i) {
                const float v = out[i * 2];
                if (!started && std::fabs(v) > 0.01f) started = true;
                if (started) left.push_back(v);
            }
            std::this_thread::sleep_for(std::chrono::microseconds(500));
            if (!started && !r.engine->playing() && guard > 4000) break;
        }
    }
    /// The first frame from @p from on at @p level (within 0.01); -1 none.
    long firstAt(float level, size_t from = 0) const {
        for (size_t i = from; i < left.size(); ++i)
            if (std::fabs(left[i] - level) < 0.01f) return (long)i;
        return -1;
    }
};

} // namespace

TEST_CASE("song engine seqs: song mode plays the order with its repeats, then stops", "[song][seqs]") {
    Rig r;
    twoSeqs(r);
    {
        std::lock_guard<std::recursive_mutex> l(r.engine->songMutex());
        r.engine->song().order = {{1, 2}, {0, 1}};
    }
    REQUIRE(r.engine->seqPlaySong(0, -1));
    REQUIRE(waitFor([&] { return r.engine->playing(); }));
    Tape t{r};
    t.run(kSpb);
    ISongEngine::SeqState st;
    REQUIRE(r.engine->seqState(st));
    CHECK(st.mode == 2);
    CHECK(st.slot == 1);
    CHECK(st.entry == 0);
    CHECK(st.pass == 0);
    t.run(kSpb * 5);
    CHECK(r.engine->underruns() == 0);                            // before the end, whose last block is short
    t.run(kSpb * 2);
    REQUIRE(t.left.size() > kSpb * 4);
    CHECK(std::fabs(t.left[10] - 0.25f) < 0.01f);               // B, twice
    CHECK(std::fabs(t.left[kSpb * 3] - 0.25f) < 0.01f);
    CHECK(t.firstAt(0.5f) == (long)(kSpb * 4));                   // then A, on its sample
    CHECK(std::fabs(t.left[kSpb * 7] - 0.5f) < 0.01f);
    CHECK(waitFor([&] { return !r.engine->playing(); }));         // and it ends after A
}

TEST_CASE("song engine seqs: a launch on BAR lands on the playing sequence's next bar", "[song][seqs]") {
    Rig r;
    twoSeqs(r, SeqLaunch::Bar);
    REQUIRE(r.engine->seqLaunch(0));
    REQUIRE(waitFor([&] { return r.engine->playing(); }));
    Tape t{r};
    t.run(kSpb + kSpb / 4);                                      // into A's second bar
    REQUIRE(r.engine->seqLaunch(1));
    ISongEngine::SeqState st;
    REQUIRE(waitFor([&] { r.engine->seqState(st); return st.queued == 1; }));
    CHECK(st.slot == 0);
    CHECK(st.mode == 1);
    t.run(kSpb * 3);
    CHECK(t.firstAt(0.25f) == (long)(kSpb * 2));                 // bar 3 of the timeline played
    r.engine->seqState(st);
    CHECK(st.slot == 1);
    CHECK(st.queued == -1);
    /* B goes round (THEN = LOOP): two passes on, still B. */
    t.run(kSpb * 4);
    CHECK(std::fabs(t.left.back() - 0.25f) < 0.01f);
    CHECK(r.engine->underruns() == 0);
    r.engine->stop();
}

TEST_CASE("song engine seqs: END waits for the pass; pressing again calls it off", "[song][seqs]") {
    Rig r;
    twoSeqs(r, SeqLaunch::End);
    REQUIRE(r.engine->seqLaunch(1));                             // stopped: at once
    REQUIRE(waitFor([&] { return r.engine->playing(); }));
    Tape t{r};
    t.run(kSpb / 2);
    REQUIRE(r.engine->seqLaunch(0));
    ISongEngine::SeqState st;
    REQUIRE(waitFor([&] { r.engine->seqState(st); return st.queued == 0; }));
    r.engine->seqCancel();
    REQUIRE(waitFor([&] { r.engine->seqState(st); return st.queued == -1; }));
    t.run(kSpb * 3);
    CHECK(t.firstAt(0.5f) == -1);                                // A never came
    REQUIRE(r.engine->seqLaunch(0));
    t.run(kSpb * 3);
    const long a = t.firstAt(0.5f);
    REQUIRE(a > 0);
    CHECK(a % (long)(kSpb * 2) == 0);                            // on the end of one of B's passes
    r.engine->stop();
}

TEST_CASE("song engine seqs: THEN NEXT goes on to the next sequence, STOP ends", "[song][seqs]") {
    Rig r;
    twoSeqs(r);
    {
        std::lock_guard<std::recursive_mutex> l(r.engine->songMutex());
        r.engine->song().seqs[0].then = SeqThen::Next;
        r.engine->song().seqs[1].then = SeqThen::Stop;
    }
    r.engine->commit();
    REQUIRE(r.engine->seqLaunch(0));
    REQUIRE(waitFor([&] { return r.engine->playing(); }));
    Tape t{r};
    t.run(kSpb * 7);
    CHECK(t.firstAt(0.25f) == (long)(kSpb * 4));
    CHECK(waitFor([&] { return !r.engine->playing(); }));
}

TEST_CASE("song engine seqs: Arrange's play goes back to the timeline", "[song][seqs]") {
    Rig r;
    twoSeqs(r);
    REQUIRE(r.engine->seqLaunch(1));
    REQUIRE(waitFor([&] { return r.engine->playing(); }));
    Tape t{r};
    t.run(kSpb / 4);
    REQUIRE(r.engine->positionBars() >= 4.0);                    // the playhead over sequence 1's bars
    r.engine->stop();
    REQUIRE(waitFor([&] { return !r.engine->playing(); }));
    REQUIRE(r.engine->play(0));
    REQUIRE(waitFor([&] { return r.engine->playing(); }));
    ISongEngine::SeqState st;
    r.engine->seqState(st);
    CHECK(st.mode == 0);
    Tape u{r};
    u.run(kSpb / 4);
    CHECK(std::fabs(u.left[100] - 0.5f) < 0.01f);                // the timeline's bar 1: A
    r.engine->stop();
}

TEST_CASE("song engine seqs: a sequence made longer while it plays goes round all of it", "[song][seqs]") {
    Rig r;
    twoSeqs(r);
    {
        std::lock_guard<std::recursive_mutex> l(r.engine->songMutex());
        REQUIRE(r.engine->song().seqSetBars(1, 1, kSpb));          // B: one bar of b.wav
    }
    r.engine->commit();
    REQUIRE(r.engine->seqLaunch(1));
    REQUIRE(waitFor([&] { return r.engine->playing(); }));
    Tape t{r};
    t.run(kSpb / 2);
    {
        std::lock_guard<std::recursive_mutex> l(r.engine->songMutex());
        REQUIRE(r.engine->song().seqSetBars(1, 4, kSpb));          // 1 bar to 4 in its first pass
    }
    r.engine->commit();
    t.run(kSpb);
    ISongEngine::SeqState st;
    REQUIRE(r.engine->seqState(st));
    CHECK(st.slot == 1);
    CHECK(st.pass == 0);                                           // not round at bar 1
    CHECK(st.seqBars > 1.0);
    t.run(kSpb * 3);
    REQUIRE(t.left.size() > kSpb * 4 + kSpb / 4);
    CHECK(std::fabs(t.left[kSpb + kSpb / 2] - 0.25f) < 0.01f);  // b.wav's second bar
    CHECK(std::fabs(t.left[kSpb * 3]) < 0.01f);                   // the two bars past it: silence
    CHECK(std::fabs(t.left[kSpb * 4 + kSpb / 4] - 0.25f) < 0.01f); // round again at bar 4
    CHECK(r.engine->underruns() == 0);

    /* Shorter than where the playhead is: that pass ends at once. */
    REQUIRE(r.engine->seqState(st));
    REQUIRE(st.seqBars > 0.0);
    const uint16_t was = st.pass;
    t.run(kSpb + kSpb / 2);                                        // past bar 1 of this pass
    {
        std::lock_guard<std::recursive_mutex> l(r.engine->songMutex());
        REQUIRE(r.engine->song().seqSetBars(1, 1, kSpb));
    }
    r.engine->commit();
    t.run(kSpb / 4);
    REQUIRE(r.engine->seqState(st));
    CHECK(st.pass == was + 1);                                     // the next pass, one bar long
    CHECK(st.seqBars < 1.0);
    r.engine->stop();
}
