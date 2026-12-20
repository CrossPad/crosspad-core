// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>
#include "crosspad/song/AudioSong.hpp"

#include <filesystem>
#include <string>

using namespace crosspad;
namespace fs = std::filesystem;

namespace {
constexpr uint32_t kSpb = 88200;

std::string freshProject(const char* name)
{
    const std::string dir = (fs::temp_directory_path() / "cp_core_tests" / name).string();
    fs::remove_all(dir);
    fs::create_directories(dir + "/" + AudioSong::clipsDir());
    return dir;
}

/// Three sequences of 4, 2 and 8 bars in slots 0, 5 and 2, a clip in each.
AudioSong threeSeqs()
{
    AudioSong s;
    s.bpm = 120.0f;
    s.addAudioTrack(0);
    s.seqLastBars = 4;
    REQUIRE(s.seqCreate(0));
    s.seqLastBars = 2;
    REQUIRE(s.seqCreate(5));
    s.seqLastBars = 8;
    REQUIRE(s.seqCreate(2));
    s.addClip(0, {"a.wav", 0, 4});
    s.addClip(0, {"b.wav", 4, 2});
    s.addClip(0, {"c.wav", 6, 8});
    return s;
}
} // namespace

TEST_CASE("SongSeqs: new sequences lie back to back", "[song][seqs]") {
    AudioSong s = threeSeqs();
    REQUIRE(s.seqCount() == 3);
    REQUIRE(s.seqs[0].start == 0);
    REQUIRE(s.seqs[5].start == 4);
    REQUIRE(s.seqs[2].start == 6);
    REQUIRE(s.seqs[2].end() == 14);
    REQUIRE(s.seqs[5].name == "SEQ 6");
    REQUIRE(s.seqs[5].colour == 5 % SongSeq::kColours);
    REQUIRE(s.seqs[5].launch == SeqLaunch::Bar);
    REQUIRE(s.seqAt(5) == 5);
    REQUIRE(s.seqAt(14) == -1);
    REQUIRE_FALSE(s.seqCreate(5));
}

TEST_CASE("SongSeqs: shorter hides clips, longer brings them back, then moves the rest", "[song][seqs]") {
    AudioSong s = threeSeqs();
    REQUIRE(s.seqSetBars(0, 2, kSpb));
    REQUIRE(s.seqs[0].bars == 2);
    REQUIRE(s.seqs[5].start == 4);              // nothing moved
    REQUIRE(s.seqHiddenClips(0) == 0);          // a.wav starts at 0, still inside
    s.addClip(0, {"h.wav", 3, 1});
    REQUIRE(s.seqHiddenClips(0) == 1);
    REQUIRE(s.seqSetBars(0, 4, kSpb));          // the gap again: nothing moves
    REQUIRE(s.seqs[5].start == 4);
    REQUIRE(s.seqHiddenClips(0) == 0);
    REQUIRE(s.seqSetBars(0, 6, kSpb));          // past the next one: it and the rest move 2 later
    REQUIRE(s.seqs[5].start == 6);
    REQUIRE(s.seqs[2].start == 8);
    REQUIRE(s.tracks[0].clips.back().file == "c.wav");
    REQUIRE(s.tracks[0].clips.back().bar == 8);
    REQUIRE(s.seqLastBars == 6);
}

TEST_CASE("SongSeqs: the loop goes with a sequence's length", "[song][seqs]") {
    AudioSong s = threeSeqs();
    s.loopStart = 4;                             // round all of slot 5 (bars 4-6)
    s.loopEnd = 6;
    REQUIRE(s.seqSetBars(5, 1, kSpb));
    REQUIRE((s.loopStart == 4 && s.loopEnd == 5));
    REQUIRE(s.seqSetBars(5, 4, kSpb));          // 1 bar to 4: the loop is 4 bars, slot 2 moves on
    REQUIRE((s.loopStart == 4 && s.loopEnd == 8));
    REQUIRE(s.seqs[2].start == 8);

    s.loopStart = 9;                             // on slot 2, which slot 5 pushes later
    s.loopEnd = 11;
    REQUIRE(s.seqSetBars(5, 6, kSpb));
    REQUIRE(s.seqs[2].start == 10);
    REQUIRE((s.loopStart == 11 && s.loopEnd == 13));

    s.loopStart = 6;                             // inside slot 5 (bars 4-10), past a shorter end
    s.loopEnd = 8;
    REQUIRE(s.seqSetBars(5, 3, kSpb));
    REQUIRE((s.loopStart == 6 && s.loopEnd == 7));
    REQUIRE(s.seqSetBars(5, 1, kSpb));          // nothing of it left: round the sequence
    REQUIRE((s.loopStart == 4 && s.loopEnd == 5));

    s.loopStart = 0;                             // round another sequence: untouched
    s.loopEnd = 4;
    REQUIRE(s.seqSetBars(5, 2, kSpb));
    REQUIRE((s.loopStart == 0 && s.loopEnd == 4));
}

TEST_CASE("SongSeqs: bars inserted into a sequence make it longer", "[song][seqs]") {
    AudioSong s = threeSeqs();
    s.insertBars(4, 3, kSpb);                    // the first bar of slot 5
    REQUIRE(s.seqs[5].start == 4);
    REQUIRE(s.seqs[5].bars == 5);
    REQUIRE(s.seqs[2].start == 9);
    s.deleteBars(4, 9, kSpb);                    // slot 5 wholly
    REQUIRE_FALSE(s.seqs[5].used());
    REQUIRE(s.seqs[5].cleared == 5);
    REQUIRE(s.seqs[2].start == 4);
}

TEST_CASE("SongSeqs: copy lays the clips after the last sequence", "[song][seqs]") {
    AudioSong s = threeSeqs();
    REQUIRE(s.seqCopy(5, 9, kSpb));
    REQUIRE(s.seqs[9].start == 14);
    REQUIRE(s.seqs[9].bars == 2);
    REQUIRE(s.seqs[9].name == s.seqs[5].name);
    bool found = false;
    for (const auto& c : s.tracks[0].clips) found = found || (c.file == "b.wav" && c.bar == 14);
    REQUIRE(found);
    REQUIRE(s.seqTrackMask(9) == 1u);
    REQUIRE_FALSE(s.seqCopy(5, 5, kSpb));
    REQUIRE_FALSE(s.seqCopy(7, 1, kSpb));
}

TEST_CASE("SongSeqs: clear takes its bars out, its song entries stay silent", "[song][seqs]") {
    AudioSong s = threeSeqs();
    s.order = {{0, 1}, {5, 2}, {2, 1}};
    REQUIRE(s.orderBars() == 4 + 4 + 8);
    REQUIRE(s.seqClear(5, kSpb));
    REQUIRE_FALSE(s.seqs[5].used());
    REQUIRE(s.seqs[5].cleared == 2);
    REQUIRE(s.seqs[2].start == 4);
    REQUIRE(s.order.size() == 3);
    REQUIRE(s.entryBars(1) == 4);                // silence as long as it was
    for (const auto& c : s.tracks[0].clips) REQUIRE(c.file != "b.wav");
    REQUIRE(s.seqCreate(5));                     // a new one there is a new sequence
    REQUIRE(s.seqs[5].cleared == 0);
}

TEST_CASE("SongSeqs: swap moves slots, not bars; entries follow", "[song][seqs]") {
    AudioSong s = threeSeqs();
    s.order = {{0, 1}, {5, 3}};
    REQUIRE(s.seqSwap(5, 7));
    REQUIRE(s.seqs[7].start == 4);
    REQUIRE_FALSE(s.seqs[5].used());
    REQUIRE(s.order[1].seq == 7);
    REQUIRE(s.order[1].repeat == 3);
}

TEST_CASE("SongSeqs: order edits", "[song][seqs]") {
    AudioSong s = threeSeqs();
    REQUIRE(s.orderInsert(0, 2));
    REQUIRE(s.orderInsert(99, 0));
    REQUIRE(s.order.size() == 2);
    REQUIRE(s.order[1].seq == 0);
    REQUIRE(s.orderMove(1, -1));
    REQUIRE(s.order[0].seq == 0);
    REQUIRE_FALSE(s.orderMove(0, -1));
    REQUIRE(s.orderRemove(0));
    REQUIRE(s.order.size() == 1);
    REQUIRE(s.seqFreeSlot() == 1);
    REQUIRE(s.seqFreeSlot(0) == 1);
}

TEST_CASE("SongSeqs: sequences and the order survive song.json", "[song][seqs]") {
    const auto d = freshProject("cp_seqs_rt");
    AudioSong a = threeSeqs();
    a.dir = d;
    a.seqs[2].launch = SeqLaunch::End;
    a.seqs[2].then = SeqThen::Next;
    a.seqs[2].name = "CHORUS";
    a.order = {{2, 4}, {0, 1}};
    REQUIRE(a.save());
    AudioSong b;
    REQUIRE(b.load(d) == SongLoad::Loaded);
    REQUIRE(b.seqCount() == 3);
    REQUIRE(b.seqs[2].name == "CHORUS");
    REQUIRE(b.seqs[2].start == 6);
    REQUIRE(b.seqs[2].bars == 8);
    REQUIRE(b.seqs[2].launch == SeqLaunch::End);
    REQUIRE(b.seqs[2].then == SeqThen::Next);
    REQUIRE(b.order.size() == 2);
    REQUIRE(b.order[0].seq == 2);
    REQUIRE(b.order[0].repeat == 4);
    REQUIRE(b.seqLastBars == 8);
    fs::remove_all(d);
}

TEST_CASE("SongSeqs: an old song opens as one sequence played once", "[song][seqs]") {
    const auto d = freshProject("cp_seqs_old");
    AudioSong a;
    a.dir = d;
    a.addAudioTrack(0);
    a.addClip(0, {"a.wav", 2, 6});
    REQUIRE(a.save());                           // no sequences: nothing written
    AudioSong b;
    REQUIRE(b.load(d) == SongLoad::Loaded);
    REQUIRE(b.seqCount() == 1);
    REQUIRE(b.seqs[0].name == "SONG");
    REQUIRE(b.seqs[0].start == 0);
    REQUIRE(b.seqs[0].bars == 8);
    REQUIRE(b.order.size() == 1);
    REQUIRE(b.order[0].repeat == 1);

    const auto e = freshProject("cp_seqs_empty");
    AudioSong c;
    c.dir = e;
    REQUIRE(c.save());
    AudioSong f;
    REQUIRE(f.load(e) == SongLoad::Loaded);
    REQUIRE_FALSE(f.hasSeqs());
    fs::remove_all(d);
    fs::remove_all(e);
}
