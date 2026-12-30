// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a card error, a full card or no memory must not cost: the player's file
// that is on the card already. Each case makes one of them happen and looks at
// the file.
#include "failing_card.hpp"
#include "song_engine_rig.hpp"
#include "song_fakes.hpp"

#include "../src/util/JsonFile.hpp"
#include "crosspad/kit/PortableKitLoader.hpp"
#include "crosspad/sequencer/SequenceStore.hpp"
#include "crosspad/settings/SettingsIo.hpp"
#include "crosspad/song/SongScenes.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <fstream>

namespace {

const char* const kElement = ".elements/E00000001";

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void spit(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary | std::ios::trunc) << bytes;
}

/// A file that is there and does not open, for root too: a link to itself.
void unopenable(const fs::path& p) {
    fs::create_directories(p.parent_path());
    fs::remove(p);
    fs::create_symlink(p.filename(), p);
}

SongOpState editEnd(Rig& r) {
    waitFor([&] { return r.engine->editState() != SongOpState::Busy; }, 10000);
    return r.engine->editState();
}

SongOpState openEnd(Rig& r, const std::string& name) {
    REQUIRE(r.engine->requestOpen(name));
    waitFor([&] { return r.engine->openState() != SongOpState::Busy; }, 10000);
    return r.engine->openState();
}

std::string openName(Rig& r) {
    std::lock_guard<std::recursive_mutex> l(r.engine->songMutex());
    return r.engine->song().name;
}

void setBpm(Rig& r, float bpm) {
    { std::lock_guard<std::recursive_mutex> l(r.engine->songMutex()); r.engine->song().bpm = bpm; }
    r.engine->commit();
}

float bpmOnCard(Rig& r, const std::string& name) {
    AudioSong s;
    return s.load(r.platform.root + "/" + name) == SongLoad::Loaded ? s.bpm : 0.0f;
}

void placeClip(Rig& r, const char* file, int16_t value, int track, uint32_t bar, uint32_t bars) {
    const fs::path p = r.clipsDir("Demo") / file;
    fs::create_directories(p.parent_path());
    writeClip(p.string(), bars * kRate * 2, value);
    std::lock_guard<std::recursive_mutex> l(r.engine->songMutex());
    AudioSong& s = r.engine->song();
    s.bpm = 120.0f;
    s.tracks[track].inUse = true;
    s.addClip(track, {file, (uint16_t)bar, (uint16_t)bars});
}

/// An element with one clip, and scenes of its own when @p scenes.
fs::path writeElement(Rig& r, bool scenes) {
    AudioSong s;
    s.dir = r.platform.root + "/" + kElement;
    s.title = "Intro";
    s.bpm = 120.0f;
    s.tracks[0].inUse = true;
    s.addClip(0, {"a.wav", 0, 2});
    fs::create_directories(fs::path(s.dir) / AudioSong::clipsDir());
    writeClip(s.clipPath("a.wav"), kRate * 4, 8192);
    REQUIRE(s.save());
    if (scenes) spit(fs::path(s.dir) / "sequences.json", "{\"scenes\":[1,2,3]}");
    return s.dir;
}

/// Lets so many allocations through, then none: memory running out.
struct Starving final : ArduinoJson::Allocator {
    int left = 0;
    bool take() { return left > 0 && left-- > 0; }
    void* allocate(size_t n) override { return take() ? std::malloc(n) : nullptr; }
    void  deallocate(void* p) override { std::free(p); }
    void* reallocate(void* p, size_t n) override { return take() ? std::realloc(p, n) : nullptr; }
};

} // namespace

TEST_CASE("a song.json that will not open is no new song", "[song][save]") {
    Rig r;
    REQUIRE(r.open("Demo"));
    const fs::path other = fs::path(r.platform.root) / "Other" / "song.json";
    unopenable(other);
    SECTION("alone") {}
    SECTION("beside what a cut save left") {
        AudioSong old;
        old.dir = (fs::path(r.platform.root) / "Old").string();
        fs::create_directories(old.dir);
        REQUIRE(old.save());
        fs::rename(fs::path(old.dir) / "song.json", other.string() + ".bak");
    }
    AudioSong s;
    CHECK(s.load(other.parent_path().string()) == SongLoad::Unreadable);
    CHECK(openEnd(r, "Other") == SongOpState::Ready);     // with the song that is open
    CHECK(r.engine->openError() == SongOpenError::NotRead);
    CHECK(openName(r) == "Demo");
    CHECK(fs::is_symlink(other));
}

TEST_CASE("scenes that will not open are not read from what a cut save left", "[sequencer][save]") {
    Rig r;
    const fs::path path = r.dir / "sequences.json";
    r.seq.resetScenes();
    REQUIRE(SequenceStore::save(r.seq, path.string()));
    fs::rename(path, path.string() + ".bak");
    REQUIRE(SequenceStore::open(r.seq, path.string()) == SequenceLoad::Loaded);   // cut between the renames
    unopenable(path);
    CHECK(SequenceStore::open(r.seq, path.string()) == SequenceLoad::Unreadable);
}

TEST_CASE("a song that could not be saved stays open, and is saved when the card takes it", "[song][save]") {
    Rig r;
    REQUIRE(r.open("Other"));
    REQUIRE(r.open("Demo"));
    const fs::path block = fs::path(r.platform.root) / "Demo" / "song.json.tmp";
    fs::create_directories(block);                        // nothing can be written there
    setBpm(r, 133.0f);
    CHECK(openEnd(r, "Other") == SongOpState::Ready);     // with the song that is open
    CHECK(r.engine->openError() == SongOpenError::OpenNotSaved);
    CHECK(openName(r) == "Demo");
    SECTION("asked again on a card that never takes it: without the edits") {
        CHECK(openEnd(r, "Other") == SongOpState::Ready);
        CHECK(r.engine->openError() == SongOpenError::None);
        CHECK(openName(r) == "Other");
    }
    fs::remove(block);
    SECTION("asked again") {
        CHECK(openEnd(r, "Other") == SongOpState::Ready);
        CHECK(openName(r) == "Other");
        CHECK(bpmOnCard(r, "Demo") == 133.0f);
    }
    SECTION("by itself") {
        CHECK(waitFor([&] { return bpmOnCard(r, "Demo") == 133.0f; }, 8000));
    }
}

TEST_CASE("going on without the edits is said of those edits only", "[song][save]") {
    Rig r;
    REQUIRE(r.open("Other"));
    REQUIRE(r.open("Demo"));
    const fs::path block = fs::path(r.platform.root) / "Demo" / "song.json.tmp";
    fs::create_directories(block);                        // nothing can be written there
    setBpm(r, 133.0f);
    CHECK(waitFor([&] { return r.engine->saveState() == SongSaveState::Failing; }));
    openEnd(r, "Other");
    CHECK(r.engine->openError() == SongOpenError::OpenNotSaved);
    setBpm(r, 140.0f);                                    // the player stays, and goes on
    openEnd(r, "Other");
    CHECK(r.engine->openError() == SongOpenError::OpenNotSaved);
    CHECK(openName(r) == "Demo");
    openEnd(r, "Other");
    CHECK(openName(r) == "Other");
    CHECK(r.engine->saveState() == SongSaveState::Saved);
}

TEST_CASE("a song left as a .tmp by a power cut is saved after a save that failed", "[song][save]") {
    Rig r;
    REQUIRE(r.open("Demo"));
    setBpm(r, 120.0f);
    REQUIRE(waitFor([&] { return bpmOnCard(r, "Demo") == 120.0f; }, 8000));
    REQUIRE(r.open("Other"));
    const fs::path file = fs::path(r.platform.root) / "Demo" / "song.json";
    fs::rename(file, file.string() + ".tmp");
    REQUIRE(r.open("Demo"));
    {
        test::FullCard full(64);
        setBpm(r, 133.0f);
        REQUIRE(waitFor([&] { return r.engine->saveState() == SongSaveState::Failing; }));
    }
    CHECK(bpmOnCard(r, "Demo") == 120.0f);
    setBpm(r, 134.0f);
    CHECK(waitFor([&] { return bpmOnCard(r, "Demo") == 134.0f; }, 8000));
}

TEST_CASE("a song whose folder is not on the card keeps no other song shut", "[song][save]") {
    Rig r;
    REQUIRE(r.open("Demo"));
    fs::remove_all(r.platform.root);                      // another card in the slot
    setBpm(r, 133.0f);
    CHECK(openEnd(r, "Other") == SongOpState::Ready);
    CHECK(r.engine->openError() == SongOpenError::OpenNotSaved);   // said first: those edits go
    CHECK(openEnd(r, "Other") == SongOpState::Ready);
    CHECK(openName(r) == "Other");
    CHECK_FALSE(fs::exists(fs::path(r.platform.root) / "Demo"));
}

TEST_CASE("an unsaved song is not written over another card's song of its name", "[song][save]") {
    Rig r;
    REQUIRE(r.open("Demo"));
    setBpm(r, 120.0f);
    REQUIRE(waitFor([&] { return bpmOnCard(r, "Demo") == 120.0f; }, 8000));
    const fs::path file = fs::path(r.platform.root) / "Demo" / "song.json";
    const std::string mine = slurp(file);
    AudioSong other;
    other.dir = file.parent_path().string();
    other.bpm = 77.0f;
    r.platform.storage.store(false);                      // the card is out
    setBpm(r, 133.0f);
    REQUIRE(other.save());                                // and this is the one that goes in
    const std::string theirs = slurp(file);
    r.platform.storage.store(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(7000));   // past the retry
    CHECK(slurp(file) == theirs);
    CHECK(r.engine->saveState() == SongSaveState::OtherSong);

    SECTION("the first card is back") {
        spit(file, mine);
        CHECK(waitFor([&] { return bpmOnCard(r, "Demo") == 133.0f; }, 12000));
        CHECK(waitFor([&] { return r.engine->saveState() == SongSaveState::Saved; }));
    }
    SECTION("the other card's song is opened") {
        CHECK(openEnd(r, "Demo") == SongOpState::Ready);
        CHECK(r.engine->openError() == SongOpenError::OpenNotSaved);
        CHECK(openEnd(r, "Demo") == SongOpState::Ready);
        std::lock_guard<std::recursive_mutex> l(r.engine->songMutex());
        CHECK(r.engine->song().bpm == 77.0f);
    }
}

TEST_CASE("a song is not written into another card's folder of its name", "[song][save]") {
    Rig r;
    REQUIRE(r.open("Demo"));
    setBpm(r, 120.0f);
    REQUIRE(waitFor([&] { return bpmOnCard(r, "Demo") == 120.0f; }, 8000));
    const fs::path file = fs::path(r.platform.root) / "Demo" / "song.json";
    const fs::path away = r.dir / "first card.json";
    fs::rename(file, away);                               // its Demo has clips, and no song.json
    setBpm(r, 133.0f);
    REQUIRE(waitFor([&] { return r.engine->saveState() == SongSaveState::OtherSong; }, 8000));
    CHECK_FALSE(fs::exists(file));
    fs::rename(away, file);
    CHECK(waitFor([&] { return bpmOnCard(r, "Demo") == 133.0f; }, 15000));
    CHECK(waitFor([&] { return r.engine->saveState() == SongSaveState::Saved; }, 2000));
}

TEST_CASE("edits that could not be saved outlive an open that fails", "[song][save]") {
    Rig r;
    REQUIRE(r.open("Demo"));
    const fs::path demo = fs::path(r.platform.root) / "Demo", away = r.dir / "away";
    setBpm(r, 120.0f);
    REQUIRE(waitFor([&] { return bpmOnCard(r, "Demo") == 120.0f; }, 8000));
    const fs::path other = fs::path(r.platform.root) / "Other" / "song.json";
    spit(other, "x");
    unopenable(other);
    fs::rename(demo, away);                               // another card in the slot
    setBpm(r, 133.0f);
    CHECK(openEnd(r, "Other") == SongOpState::Ready);
    CHECK(r.engine->openError() == SongOpenError::OpenNotSaved);
    CHECK(openEnd(r, "Other") == SongOpState::Ready);
    CHECK(r.engine->openError() == SongOpenError::NotRead);
    CHECK(openName(r) == "Demo");
    fs::rename(away, demo);
    CHECK(waitFor([&] { return bpmOnCard(r, "Demo") == 133.0f; }, 8000));
}

TEST_CASE("a card that goes while a song opens gives no new song", "[song][save]") {
    Rig r;
    REQUIRE(r.open("Demo"));
    /* The folders are made, and then there is no card: nothing opens, stat() says Missing. */
    struct Going final : crosspad::PosixFileSystem {
        std::string dir, clips;
        std::atomic<bool> gone{false};
        fs::path away;
        bool makeDir(const char* path) override {
            const bool ok = PosixFileSystem::makeDir(path);
            if (clips == path) { fs::rename(dir, away); gone.store(true); }
            return ok;
        }
    } card;
    const fs::path other = fs::path(r.platform.root) / "Other" / "song.json";
    AudioSong s;
    s.dir = other.parent_path().string();
    s.bpm = 77.0f;
    fs::create_directories(s.dir);
    REQUIRE(s.save());
    card.dir = s.dir;
    card.clips = s.dir + "/" + AudioSong::clipsDir();
    card.away = r.dir / "away";
    {
        test::UseFileSystem use(card);
        CHECK(openEnd(r, "Other") == SongOpState::Ready);
        CHECK(r.engine->openError() == SongOpenError::NotRead);
        CHECK(openName(r) == "Demo");
        r.engine.reset();                                 // its worker asks the card until then
    }
}

TEST_CASE("a new clip never takes the name of one the card would not answer for", "[song][save]") {
    Rig r;
    REQUIRE(r.open("Demo"));
    placeClip(r, "a.wav", 1000, 1, 0, 1);
    placeClip(r, "b.wav", 300, 2, 0, 1);
    r.engine->commit();
    test::FailingCard card;
    test::UseFileSystem use(card);
    SECTION("merge") {
        const fs::path mine = r.clipsDir("Demo") / "merge_01.wav";
        spit(mine, "an earlier merge");
        card.failStat(mine.string());
        REQUIRE(r.engine->requestMerge(0b0110, 0, 1));
        REQUIRE(editEnd(r) == SongOpState::Ready);
        CHECK(slurp(mine) == "an earlier merge");
        CHECK(fs::exists(r.clipsDir("Demo") / "merge_02.wav"));
    }
    SECTION("import") {
        const fs::path mine = r.clipsDir("Demo") / "take.wav";
        spit(mine, "an earlier take");
        card.failStat(mine.string());
        const std::string src = (r.dir / "take.wav").string();
        writeClip(src, kRate, 70);
        REQUIRE(r.engine->requestImport(src, 0, 0, 3, 5, 0));
        REQUIRE(editEnd(r) == SongOpState::Ready);
        CHECK(slurp(mine) == "an earlier take");
        CHECK(fs::exists(r.clipsDir("Demo") / "take_2.wav"));
    }
    r.engine.reset();                                     // its worker asks the card until then
}

TEST_CASE("a clip that cannot be read is not mixed down as silence", "[song][merge][exportwav][save]") {
    Rig r;
    REQUIRE(r.open("Demo"));
    placeClip(r, "a.wav", 1000, 1, 0, 1);
    placeClip(r, "b.wav", 300, 2, 0, 1);
    r.engine->commit();
    const fs::path clips = r.clipsDir("Demo"), wav = clips.parent_path() / "Demo.wav";
    spit(wav, "an earlier export");
    test::FailingCard card;
    test::UseFileSystem use(card);
    bool merge = true;
    SECTION("merge, a clip that will not open") { unopenable(clips / "b.wav"); }
    SECTION("merge, a clip that is gone") { fs::remove(clips / "b.wav"); }
    SECTION("merge, a read that fails") { card.failRead((clips / "b.wav").string()); }
    SECTION("export, a clip that will not open") { merge = false; unopenable(clips / "b.wav"); }
    SECTION("export, a clip that is gone") { merge = false; fs::remove(clips / "b.wav"); }
    SECTION("export, a read that fails") { merge = false; card.failRead((clips / "b.wav").string()); }

    if (merge) REQUIRE(r.engine->requestMerge(0b0110, 0, 1));
    else REQUIRE(r.engine->requestExportWav());
    CHECK(editEnd(r) == SongOpState::Failed);

    CHECK(slurp(wav) == "an earlier export");
    CHECK_FALSE(fs::exists(wav.string() + ".tmp"));
    CHECK_FALSE(fs::exists(clips / "merge_01.wav"));
    if (!merge) {
        const auto report = r.engine->editReport();
        REQUIRE(report.size() == 1);
        CHECK(report[0] == "b.wav cannot be read.");
    }
    {
        std::lock_guard<std::recursive_mutex> l(r.engine->songMutex());
        const AudioSong& s = r.engine->song();
        REQUIRE(s.tracks[1].clips.size() == 1);
        REQUIRE(s.tracks[2].clips.size() == 1);
        CHECK(s.tracks[1].clips[0].file == "a.wav");
        CHECK(s.tracks[2].clips[0].file == "b.wav");
    }
    r.engine.reset();                                     // its worker asks the card until then
}

TEST_CASE("a clip shorter than its header says is mixed down as it plays", "[song][exportwav][save]") {
    Rig r;
    REQUIRE(r.open("Demo"));
    placeClip(r, "a.wav", 1000, 1, 0, 1);
    r.engine->commit();
    const fs::path clip = r.clipsDir("Demo") / "a.wav";
    fs::resize_file(clip, fs::file_size(clip) / 2);
    REQUIRE(r.engine->requestExportWav());
    CHECK(editEnd(r) == SongOpState::Ready);
}

TEST_CASE("an export that cannot take its name keeps the one before", "[song][exportwav][save]") {
    Rig r;
    REQUIRE(r.open("Demo"));
    placeClip(r, "a.wav", 1000, 1, 0, 1);
    r.engine->commit();
    const fs::path wav = r.clipsDir("Demo").parent_path() / "Demo.wav";
    spit(wav, "an earlier export");
    test::FailingCard card;
    test::UseFileSystem use(card);
    card.failStat(wav.string());
    REQUIRE(r.engine->requestExportWav());
    CHECK(editEnd(r) == SongOpState::Failed);
    CHECK(slurp(wav) == "an earlier export");
    r.engine.reset();                                     // its worker asks the card until then
}

TEST_CASE("a frozen file an undo step plays from a block is kept", "[song][freeze][save]") {
    Rig r;
    REQUIRE(r.open("Demo"));
    const std::string file = ".freeze/FRZ00000001.wav";
    const fs::path wav = r.clipsDir("Demo") / file;
    fs::create_directories(wav.parent_path());
    writeClip(wav.string(), kRate * 2, 500);
    {
        std::lock_guard<std::recursive_mutex> l(r.engine->songMutex());
        AudioSong& s = r.engine->song();
        s.bpm = 120.0f;
        s.length = 4;
        REQUIRE(s.addSeqTrack(0, SeqSource::Kit, 0));
        SeqNote n;
        n.pad = 1;
        n.vel = 100;
        s.putSeqTake(0, 0, makeSeqPattern(1, {n}), s.samplesPerBar(kRate));
        s.tracks[1].inUse = true;
        s.addClip(1, {file, 0, 1});                       // as a bounced track plays it
        s.armed = -1;
    }
    r.engine->commit();
    std::this_thread::sleep_for(std::chrono::milliseconds(800));   // a step of its own
    {
        std::lock_guard<std::recursive_mutex> l(r.engine->songMutex());
        r.engine->song().tracks[1].clips.clear();
    }
    r.engine->commit();
    REQUIRE(r.engine->undoSteps() >= 1);
    {
        std::lock_guard<std::recursive_mutex> l(r.engine->songMutex());
        r.engine->song().tracks[0].freeze.push_back({file, 0, 1});   // the render this one replaces
    }
    std::vector<float> out(kBlock * 2), bus(kBlock * 2, 0.25f);
    REQUIRE(r.engine->freezeTrack(0));
    for (int i = 0; i < 4000 && r.engine->bounceStatus().state == BounceState::Running; ++i) {
        r.block(out, bus);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    REQUIRE(r.engine->bounceStatus().state == BounceState::Done);
    CHECK(fs::exists(wav));
    REQUIRE(r.engine->undo());
    std::lock_guard<std::recursive_mutex> l(r.engine->songMutex());
    REQUIRE(r.engine->song().tracks[1].clips.size() == 1);
    CHECK(r.engine->song().tracks[1].clips[0].file == file);
}

TEST_CASE("an element's snapshot and a card that does not answer", "[element][snapshot][save]") {
    Rig r;
    Services svc(r.engine.get(), nullptr);
    const fs::path dir = writeElement(r, true);
    REQUIRE(r.open("Demo"));
    const std::string scenes = slurp(dir / "sequences.json");
    test::FailingCard card;
    test::UseFileSystem use(card);
    SECTION("the one kept is not written over") {
        REQUIRE(r.engine->requestSnapshot(kElement));
        REQUIRE(editEnd(r) == SongOpState::Ready);
        const std::string kept = slurp(dir / "song.orig.json");
        spit(dir / "song.json", "changed");
        card.failStat((dir / "song.orig.json").string());
        REQUIRE(r.engine->requestSnapshot(kElement));
        CHECK(editEnd(r) == SongOpState::Failed);
        CHECK(slurp(dir / "song.orig.json") == kept);
    }
    SECTION("made then, it has the scenes, and putting it back keeps them") {
        card.failStat((dir / "sequences.json").string());
        REQUIRE(r.engine->requestSnapshot(kElement));
        REQUIRE(editEnd(r) == SongOpState::Ready);
        card.heal();
        REQUIRE(r.engine->requestRestore(kElement));
        CHECK(editEnd(r) == SongOpState::Ready);
        CHECK(slurp(dir / "sequences.json") == scenes);
    }
    SECTION("put back then, it keeps them") {
        REQUIRE(r.engine->requestSnapshot(kElement));
        REQUIRE(editEnd(r) == SongOpState::Ready);
        card.failStat((dir / "sequences.orig.json").string());
        REQUIRE(r.engine->requestRestore(kElement));
        editEnd(r);
        CHECK(slurp(dir / "sequences.json") == scenes);
    }
    r.engine.reset();
}

TEST_CASE("an element is not deleted while a song that may play it cannot be read", "[element][delete][save]") {
    Rig r;
    Services svc(r.engine.get(), nullptr);
    const fs::path dir = writeElement(r, false);
    const fs::path other = fs::path(r.platform.root) / "Other" / "song.json";
    if (GENERATE(false, true)) unopenable(other);
    else spit(other, "{\"version\":9999}");              // by a newer firmware
    REQUIRE(r.open("Demo"));
    REQUIRE(r.engine->requestDeleteElement(kElement));
    CHECK(editEnd(r) == SongOpState::Failed);
    CHECK(r.engine->editReport() == std::vector<std::string>{"Other cannot be read: it may use this element.",
                                                             "Delete it once more to go on all the same."});
    CHECK(fs::exists(dir / "song.json"));
    SECTION("it never reads again: asked once more, it goes") {}
    SECTION("it is gone") { fs::remove_all(other.parent_path()); }
    REQUIRE(r.engine->requestDeleteElement(kElement));
    CHECK(editEnd(r) == SongOpState::Ready);
}

namespace {

/// A song's scenes on a card of its own.
struct ScenesRig {
    Rig r;
    test::FakeSongEngine songs;
    SongScenes scenes{r.seq, nullptr};
    test::ServicesScope scope{&songs, nullptr, nullptr};

    ScenesRig() { r.clock.setBpm(120.0f); r.seq.resetScenes(); }
    std::string root() const { return r.dir.string(); }
    void sweep(int n) { while (n-- > 0) scenes.sweep(root()); }
    /// The pads hit in the scenes @p file holds.
    static std::vector<int> pads(const fs::path& file) {
        MetronomeNode clock;
        clock.onPrepare(kBlock, kRate);
        PatternSequencer seq;
        seq.attach(&clock);
        std::vector<int> out;
        if (!SequenceStore::load(seq, file.string())) return out;
        for (uint16_t i = 0; i < seq.eventCount(0); ++i) {
            uint32_t ticks = 0;
            uint8_t pad = 0, vel = 0;
            if (seq.eventAtTicks(0, i, ticks, pad, vel)) out.push_back(pad);
        }
        std::sort(out.begin(), out.end());
        return out;
    }
    fs::path open(const char* name) {
        ++songs.generation;
        const fs::path dir = r.dir / "SONGS" / name;
        fs::create_directories(dir);
        songs.song() = AudioSong{};
        songs.song().dir = dir.string();
        return dir / "sequences.json";
    }
    void hit(uint8_t pad) {
        REQUIRE(r.seq.addEventTicks(0, 0, pad, 100));
        r.seq.markDirty();
    }
};

} // namespace

TEST_CASE("scenes on the card that stopped being readable are not saved over", "[song][scenes][save]") {
    ScenesRig s;
    const fs::path file = s.open("a");
    s.scenes.sweep(s.root());
    s.hit(5);
    s.scenes.sweep(s.root());
    REQUIRE(fs::exists(file));
    spit(file, "{\"version\":9999}");                     // a computer put a newer one there
    s.scenes.reread();
    for (int i = 0; i < 3; ++i) {
        s.r.seq.markDirty();
        s.scenes.saveSoon();
        s.scenes.sweep(s.root());
    }
    CHECK(slurp(file) == "{\"version\":9999}");
}

TEST_CASE("a song left while its folder does not answer still saves its scenes", "[song][scenes][save]") {
    ScenesRig s;
    const fs::path file = s.open("a");
    s.scenes.sweep(s.root());
    s.hit(5);
    test::FailingCard card;
    test::UseFileSystem use(card);
    card.failStat(file.parent_path().string());
    s.open("b");
    s.scenes.sweep(s.root());
    CHECK(fs::exists(file));
}

TEST_CASE("scenes the card does not take wait in memory, and every song has its own", "[song][scenes][save]") {
    ScenesRig s;
    const fs::path a = s.open("a");
    s.scenes.sweep(s.root());
    s.hit(5);
    const fs::path inTheWay = a.string() + ".tmp";
    fs::create_directories(inTheWay / "x");               // the write is refused
    fs::path b, c;
    for (int i = 0; i < 5; ++i) {
        b = s.open("b");
        s.sweep(2);
        CHECK(s.scenes.currentFile() == b.string());
        if (!i) { CHECK(s.r.seq.eventCount() == 0); s.hit(7); s.sweep(1); }
        c = s.open("c");
        s.sweep(1);
        CHECK(s.scenes.currentFile() == c.string());
        CHECK(s.r.seq.eventCount() == 0);
    }
    CHECK(s.pads(b) == std::vector<int>{7});
    CHECK_FALSE(fs::exists(a));
    CHECK(s.songs.scenesSaving == SongSaveState::Failing);

    SECTION("saved when the card takes them") {
        fs::remove_all(inTheWay);
        s.sweep(40);
        CHECK(s.pads(a) == std::vector<int>{5});
        CHECK(s.songs.scenesSaving == SongSaveState::Saved);
    }
    SECTION("their song is opened again: they are up, and saved with what is played then") {
        s.open("a");
        s.sweep(1);
        CHECK(s.r.seq.eventCount() == 1);
        s.hit(9);
        fs::remove_all(inTheWay);
        s.sweep(40);
        CHECK(s.pads(a) == std::vector<int>{5, 9});
    }
    SECTION("their song goes, and one is made under its name: they are not its") {
        fs::remove_all(a.parent_path());
        s.sweep(40);
        CHECK(s.songs.scenesSaving == SongSaveState::ScenesWait);
    }
}

TEST_CASE("scenes waiting in memory are not on the card yet, and the engine says so", "[song][scenes][save]") {
    Rig r;
    Services svc(r.engine.get(), nullptr);
    SongScenes store(r.seq, nullptr);
    const auto sweep = [&](int n) { while (n-- > 0) store.sweep(r.dir.string()); };
    REQUIRE(r.open("Demo"));
    sweep(2);
    r.seq.setSceneBars(0, 2);
    const fs::path file = store.currentFile();
    fs::create_directories(file.string() + ".tmp/x");     // the write is refused
    REQUIRE(r.open("Other"));
    sweep(1);
    REQUIRE(store.currentFile() != file.string());
    CHECK_FALSE(r.seq.dirty());
    CHECK_FALSE(r.engine->scenesSaved());
    CHECK(r.engine->saveState() == SongSaveState::Failing);
    fs::remove_all(file.string() + ".tmp");
    sweep(3);
    CHECK(r.engine->scenesSaved());
    CHECK(fs::exists(file));
}

TEST_CASE("no more songs' scenes wait in memory than there is room for: the last ones stay up", "[song][scenes][save]") {
    ScenesRig s;
    std::vector<fs::path> files;
    for (int i = 0; i < 12; ++i) {
        const fs::path f = s.open(("s" + std::to_string(i)).c_str());
        s.sweep(1);
        if (s.scenes.currentFile() != f.string()) break;
        files.push_back(f);
        fs::create_directories(f.string() + ".tmp/x");
        s.hit(5);
        s.sweep(1);
    }
    CHECK(files.size() == 5);
    CHECK(s.r.seq.eventCount() == 1);
    CHECK(s.songs.scenesSaving == SongSaveState::LastScenesUp);
    for (const fs::path& f : files) fs::remove_all(f.string() + ".tmp");
    s.sweep(80);
    CHECK(s.songs.scenesSaving == SongSaveState::Saved);
    CHECK(s.r.seq.eventCount() == 0);                     // the open song's own, at last
    for (const fs::path& f : files) CHECK(s.pads(f) == std::vector<int>{5});
}

TEST_CASE("scenes are not written over another card's song of the same name", "[song][scenes][save]") {
    ScenesRig s;
    const fs::path a = s.open("a");
    s.scenes.sweep(s.root());
    s.hit(5);
    s.scenes.sweep(s.root());
    const std::string mine = slurp(a);
    REQUIRE_FALSE(mine.empty());
    const std::string theirs = "{\"version\":1,\"scenes\":[]}";
    s.hit(7);
    fs::remove(a);
    /* Its file, or only what a cut save left there. */
    spit(a.string() + GENERATE("", ".bak", ".tmp"), theirs);
    s.sweep(3);
    CHECK(s.songs.scenesSaving == SongSaveState::OtherSong);
    std::string copy;
    REQUIRE(newestCopy(a.string(), copy));
    CHECK(slurp(copy) == theirs);

    const bool opened = GENERATE(false, true);            // the other card's song: its own scenes come in
    if (opened) {
        s.open("a");
        s.sweep(1);
        CHECK(s.r.seq.eventCount() == 0);
        s.hit(3);
        s.sweep(1);
        CHECK(s.pads(a) == std::vector<int>{3});
        CHECK(s.songs.scenesSaving == SongSaveState::ScenesWait);     // the first card's, in memory
    }
    for (const char* suffix : {".tmp", ".bak"}) fs::remove(a.string() + suffix);
    spit(a, mine);                                        // the first card again
    s.sweep(80);
    CHECK(s.pads(a) == std::vector<int>{5, 7});
    if (opened) CHECK(s.r.seq.eventCount() == 1);         // still what the other card's song has
}

TEST_CASE("scenes are not given to another card's song that has none", "[song][scenes][save]") {
    ScenesRig s;
    const fs::path a = s.open("a");
    s.sweep(1);
    s.hit(5);
    s.sweep(1);
    const bool left = GENERATE(false, true);              // in memory only, or still up
    const bool reread = GENERATE(false, true);
    const fs::path away = s.r.dir / "first card";
    s.hit(6);
    if (left) {
        fs::create_directories(a.string() + ".tmp/x");
        s.open("b");
        s.sweep(1);
        REQUIRE(s.songs.scenesSaving == SongSaveState::Failing);
        fs::remove_all(a.string() + ".tmp");
    }
    fs::rename(a.parent_path(), away);
    const bool folder = GENERATE(false, true);
    if (folder) fs::create_directories(a.parent_path());  // its "a" plays clips only
    if (reread) s.scenes.reread();
    s.sweep(40);
    CHECK_FALSE(fs::exists(a));
    CHECK(s.songs.scenesSaving == (left ? SongSaveState::ScenesWait : folder ? SongSaveState::OtherSong : SongSaveState::Failing));

    fs::remove_all(a.parent_path());
    fs::rename(away, a.parent_path());                    // the first card again
    if (!left) s.hit(7);
    s.sweep(80);
    CHECK(s.pads(a) == (left ? std::vector<int>{5, 6} : std::vector<int>{5, 6, 7}));
    CHECK(s.songs.scenesSaving == SongSaveState::Saved);
}

TEST_CASE("a song deleted takes its scenes with it", "[song][scenes][save]") {
    ScenesRig s;
    s.songs.generation = 1;
    const fs::path a = s.open("a");
    s.sweep(1);
    s.hit(5);
    s.songs.deleted = s.songs.generation;
    fs::remove_all(a.parent_path());
    s.open("a");                                          // the only song: a new one under its name
    s.sweep(3);
    CHECK(s.r.seq.eventCount() == 0);
    CHECK_FALSE(fs::exists(a));
}

TEST_CASE("a song renamed keeps scenes that were not saved yet", "[song][scenes][save]") {
    ScenesRig s;
    s.songs.generation = 1;
    const fs::path a = s.open("a");
    s.sweep(1);
    s.hit(5);
    const fs::path to = a.parent_path().parent_path() / "renamed";
    fs::rename(a.parent_path(), to);
    s.songs.song().dir = to.string();
    s.sweep(2);
    CHECK(s.r.seq.eventCount() == 1);
    CHECK(s.pads(to / "sequences.json") == std::vector<int>{5});
}

TEST_CASE("no card is not a song without scenes", "[song][scenes][save]") {
    ScenesRig s;
    const fs::path a = s.open("a");
    s.scenes.sweep((s.r.dir / "unmounted").string());
    CHECK(s.scenes.currentFile().empty());
    s.scenes.sweep(s.root());
    CHECK(s.scenes.currentFile() == a.string());
}

TEST_CASE("the old shared scenes are not given up because they would not open once", "[song][scenes][save]") {
    ScenesRig s;
    const fs::path shared = s.root() + SongScenes::kLegacyFile;
    const fs::path mark = s.root() + SongScenes::kAdoptedMark;
    s.hit(5);
    fs::create_directories(shared.parent_path());
    REQUIRE(SequenceStore::save(s.r.seq, shared.string()));
    s.r.seq.resetScenes();
    s.r.seq.clearDirty();
    const std::string bytes = slurp(shared);
    unopenable(shared);
    const fs::path a = s.open("a");
    for (int i = 0; i < 2; ++i) s.scenes.sweep(s.root());
    CHECK_FALSE(fs::exists(mark));
    CHECK(s.scenes.currentFile().empty());
    CHECK(s.songs.scenesSaving == SongSaveState::ScenesNotRead);

    SECTION("it reads: they are the song's") {
        fs::remove(shared);
        spit(shared, bytes);
        s.scenes.sweep(s.root());
        CHECK(s.r.seq.eventCount() == 1);
        CHECK(s.scenes.currentFile() == a.string());
        CHECK(fs::exists(mark));
    }
    SECTION("something is played first: that is the song's, the shared ones wait") {
        s.hit(7);
        s.scenes.sweep(s.root());
        s.scenes.sweep(s.root());
        CHECK(s.scenes.currentFile() == a.string());
        CHECK(fs::exists(a));
        CHECK_FALSE(fs::exists(mark));
    }
}

TEST_CASE("a kit saved with no memory left keeps its kit.json", "[kit][save]") {
    Rig r;
    const fs::path file = r.dir / "crosspad" / "kits" / "A" / "kit.json";
    spit(file, "{\"name\":\"A\",\"pads\":[]}");
    PortableKitLoader loader(r.dir.string());
    KitInfo kit;
    REQUIRE(loader.readKitCopy("/crosspad/kits/A/kit.json", kit));
    REQUIRE(loader.saveKit(kit));
    const std::string good = slurp(file);
    int refused = 0;
    for (int n = 0; n < 6; ++n) {
        Starving memory;
        memory.left = n;
        loader.setJsonAllocator(&memory);
        const bool saved = loader.saveKit(kit);
        loader.setJsonAllocator(nullptr);
        if (!saved) ++refused;
        CHECK(slurp(file) == good);
    }
    CHECK(refused > 0);
}

TEST_CASE("an instrument's unsaved edits stay when another kit is loaded", "[kit][save]") {
    Rig r;
    for (const char* name : {"A", "B"})
        spit(r.dir / "crosspad" / "kits" / name / "kit.json", std::string("{\"name\":\"") + name + "\",\"pads\":[]}");
    PortableKitLoader loader(r.dir.string());
    loader.scanKits("/crosspad/kits");
    REQUIRE(loader.getKitCount() == 2);
    REQUIRE(loader.loadKit(*loader.getKit(0)).success);
    loader.getKit(0)->instrument.dirty = true;            // its zones, edited: read again, they are the card's
    REQUIRE(loader.loadKit(*loader.getKit(1)).success);
    loader.releaseRetiredKit();
    CHECK(loader.getKit(0)->parsed);
}

TEST_CASE("a settings export that fails keeps the one before", "[settings][io][save]") {
    Rig r;
    const std::string path = (r.dir / "settings.json").string();
    REQUIRE(settingsExportAll(*CrosspadSettings::getInstance(), path.c_str()).ok);
    const std::string good = slurp(path);
    bool ok = true;
    { test::FullCard full(64); ok = settingsExportAll(*CrosspadSettings::getInstance(), path.c_str()).ok; }
    CHECK_FALSE(ok);
    CHECK(slurp(path) == good);
}
