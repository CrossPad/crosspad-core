// SPDX-License-Identifier: GPL-3.0-or-later
//
// A save fails at each of its steps in turn, and each time: a restart there reads
// the file from before it or the new one; once the card works again the next save
// is on it; and a file somebody else put there is never written over.
#ifdef CROSSPAD_WRAP_STDIO

#include "card_steps.hpp"
#include "song_engine_rig.hpp"
#include "song_fakes.hpp"

#include "../src/util/JsonFile.hpp"
#include "crosspad/sequencer/MetronomeNode.hpp"
#include "crosspad/sequencer/PatternSequencer.hpp"
#include "crosspad/sequencer/SequenceStore.hpp"
#include "crosspad/song/SongScenes.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <random>

using test::StepCard;

extern "C" {
FILE* __real_fopen(const char* path, const char* mode);
int __real_fclose(FILE* f);
int __real_rename(const char* from, const char* to);
int __real_remove(const char* path);

FILE* __wrap_fopen(const char* path, const char* mode)
{
    StepCard* c = StepCard::active();
    if (!c || !c->mine(path)) return __real_fopen(path, mode);
    const bool write = mode[0] == 'w';
    const StepCard::Verdict v = c->step(write ? StepCard::Op::OpenWrite : StepCard::Op::OpenRead, path);
    FILE* f = v.done ? __real_fopen(path, mode) : nullptr;
    if (f && !v.ok) { __real_fclose(f); f = nullptr; }
    if (f && write) { std::lock_guard<std::mutex> l(c->m); c->written.insert(f); }
    return f;
}

int __wrap_fclose(FILE* f)
{
    StepCard* c = StepCard::active();
    bool mine = false;
    if (c) { std::lock_guard<std::mutex> l(c->m); mine = c->written.erase(f) != 0; }
    if (!mine) return __real_fclose(f);
    const std::string path = c->pathOf(f);
    const StepCard::Verdict v = c->step(StepCard::Op::Close, path);
    const int r = __real_fclose(f);
    if (!v.done) {                                        // what was still in the buffer did not land
        std::error_code ec;
        fs::resize_file(path, fs::file_size(path, ec) / 2, ec);
    }
    return v.ok ? r : EOF;
}

int __wrap_rename(const char* from, const char* to)
{
    StepCard* c = StepCard::active();
    if (!c || !c->mine(from)) return __real_rename(from, to);
    const StepCard::Verdict v = c->step(StepCard::Op::Rename, to);
    const int r = !v.done || fs::exists(to) ? -1 : __real_rename(from, to);
    return v.ok ? r : -1;
}

int __wrap_remove(const char* path)
{
    StepCard* c = StepCard::active();
    if (!c || !c->mine(path)) return __real_remove(path);
    const StepCard::Verdict v = c->step(StepCard::Op::Remove, path);
    const int r = v.done ? __real_remove(path) : -1;
    return v.ok ? r : -1;
}
}

namespace test {

namespace { std::atomic<StepCard*> s_active{nullptr}; }

StepCard::StepCard(std::string root) : root_(std::move(root)) { s_active.store(this); }
StepCard::~StepCard() { s_active.store(nullptr); }
StepCard* StepCard::active() { return s_active.load(); }
bool StepCard::mine(const char* path) const { return std::string(path).rfind(root_, 0) == 0; }

void StepCard::failAt(int at, Fails how, bool goneIsMissing)
{
    std::lock_guard<std::mutex> l(m);
    step_ = 0;
    at_ = at;
    how_ = how;
    goneIsMissing_ = goneIsMissing;
    out_ = false;
}

void StepCard::failWhen(std::function<bool(Op, const std::string&)> when, bool done)
{
    std::lock_guard<std::mutex> l(m);
    when_ = std::move(when);
    whenDone_ = done;
}

void StepCard::heal()
{
    std::lock_guard<std::mutex> l(m);
    at_ = -1;
    out_ = false;
    when_ = nullptr;
}

StepCard::Verdict StepCard::step(Op op, const std::string& path)
{
    std::lock_guard<std::mutex> l(m);
    if (when_ && when_(op, path)) return {whenDone_, false};
    if (out_) return {false, false};
    if (step_++ != at_) return {};
    out_ = how_ == Fails::Out || how_ == Fails::OutDone;
    return {how_ == Fails::OnceDone || how_ == Fails::OutDone, false};
}

std::string StepCard::pathOf(FILE* f)
{
    std::error_code ec;
    return fs::read_symlink("/proc/self/fd/" + std::to_string(fileno(f)), ec).string();
}

FsStat StepCard::stat(const char* path, FileStat* out)
{
    if (mine(path) && !step(Op::Stat, path).ok) return out_ && goneIsMissing_ ? FsStat::Missing : FsStat::Failed;
    return PosixFileSystem::stat(path, out);
}

} // namespace test

namespace {

struct Dir {
    fs::path path = fs::temp_directory_path() / ("savesteps_" + std::to_string(std::random_device{}()));
    Dir() { fs::create_directories(path); }
    ~Dir() { std::error_code ec; fs::remove_all(path, ec); }
};

std::string slurp(const std::string& p)
{
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void spit(const std::string& p, const std::string& text) { std::ofstream(p, std::ios::binary) << text; }

constexpr const char* kA = "{\"v\":1}";
constexpr const char* kB = "{\"v\":0}";
constexpr const char* kCut = "{\"v\":";
constexpr const char* kTheirs = "{\"v\":9}";

/// What a save can find: path, .tmp and .bak; null for none.
struct Start { const char* path; const char* tmp; const char* bak; const char* reads; };
constexpr Start kStarts[] = {
    {nullptr, nullptr, nullptr, nullptr}, {kA, nullptr, nullptr, kA}, {nullptr, kA, nullptr, kA},
    {nullptr, nullptr, kA, kA},           {kA, nullptr, kB, kA},      {nullptr, kA, kB, kA},
    {kA, kCut, nullptr, kA},              {nullptr, kCut, kA, kA},    {kA, kB, nullptr, kA},
};

void put(const std::string& path, const Start& s)
{
    std::error_code ec;
    for (const char* suffix : {"", ".tmp", ".bak"}) fs::remove(path + suffix, ec);
    if (s.path) spit(path, s.path);
    if (s.tmp) spit(path + ".tmp", s.tmp);
    if (s.bak) spit(path + ".bak", s.bak);
}

/// What a restart now would read; "" for no file.
std::string reads(const std::string& path)
{
    std::string copy;
    REQUIRE(newestCopy(path, copy));
    return copy.empty() ? std::string() : slurp(copy);
}

bool write(const std::string& path, int v, OwnFile& own)
{
    JsonDocument doc;
    doc["v"] = v;
    return writeJsonFile(doc, path, &own);
}

std::string text(int v) { return "{\"v\":" + std::to_string(v) + "}"; }

constexpr StepCard::Fails kFails[] = {StepCard::Fails::Once, StepCard::Fails::OnceDone, StepCard::Fails::Out,
                                      StepCard::Fails::OutDone};

template <typename F> void everyFailure(F each)
{
    for (const StepCard::Fails how : kFails)
        for (const bool missing : {false, true}) each(how, missing);
}

} // namespace

TEST_CASE("a save that fails at any step costs neither the file nor the next save", "[save][steps]")
{
    Dir d;
    const std::string path = (d.path / "song.json").string();
    StepCard card(d.path.string());
    int walked = 0;
    for (const Start& s : kStarts) everyFailure([&](StepCard::Fails how, bool missing) {
        for (int n = 0;; ++n) {
            INFO("start " << (&s - kStarts) << ", fails " << (int)how << (missing ? " missing" : "") << ", step " << n);
            put(path, s);
            OwnFile own;
            REQUIRE(readOwn(path, own));
            card.failAt(n, how, missing);
            const bool saved = write(path, 3, own);
            const bool past = card.steps() <= n;
            card.heal();
            const std::string now = reads(path);
            const bool whole = now == text(3) || now == (s.reads ? s.reads : "");
            REQUIRE(whole);
            if (saved) REQUIRE(now == text(3));
            REQUIRE_FALSE(own.foreign());

            /* Somebody else's file, whichever name it is under. */
            for (const Start& theirs : {Start{kTheirs, nullptr, nullptr, nullptr}, Start{nullptr, kTheirs, nullptr, nullptr},
                                        Start{nullptr, nullptr, kTheirs, nullptr}}) {
                Dir other;
                const std::string there = (other.path / "song.json").string();
                put(there, theirs);
                OwnFile mine = own;
                REQUIRE_FALSE(write(there, 4, mine));
                REQUIRE(mine.foreign());
                REQUIRE(reads(there) == kTheirs);
            }

            /* A card where the song has no such file: not a place for this one either. */
            if (own.wasThere()) {
                Dir other;
                const std::string there = (other.path / "song.json").string();
                OwnFile mine = own;
                REQUIRE_FALSE(write(there, 4, mine));
                REQUIRE(mine.foreign());
                REQUIRE(mine.wasThere());
                REQUIRE(fs::is_empty(other.path));
            }

            REQUIRE(write(path, 4, own));
            REQUIRE(slurp(path) == text(4));
            REQUIRE_FALSE(fs::exists(path + ".tmp"));
            REQUIRE_FALSE(fs::exists(path + ".bak"));
            ++walked;
            if (past) break;
        }
    });
    CHECK(walked > 500);
}

TEST_CASE("two saves that fail at any two steps leave the third its file", "[save][steps]")
{
    Dir d;
    const std::string path = (d.path / "song.json").string();
    StepCard card(d.path.string());
    for (const Start& s : {kStarts[1], kStarts[2], kStarts[0]}) everyFailure([&](StepCard::Fails how, bool missing) {
        for (int n = 0, past = 0; !past; ++n) {
            for (int k = 0;; ++k) {
                INFO("fails " << (int)how << (missing ? " missing" : "") << ", steps " << n << " and " << k);
                put(path, s);
                OwnFile own;
                REQUIRE(readOwn(path, own));
                card.failAt(n, how, missing);
                write(path, 3, own);
                past = card.steps() <= n;
                card.failAt(k, how, missing);
                write(path, 4, own);
                const bool last = card.steps() <= k;
                card.heal();
                REQUIRE_FALSE(own.foreign());
                const std::string now = reads(path);
                const bool whole = now == text(3) || now == text(4) || now == (s.reads ? s.reads : "");
                REQUIRE(whole);
                REQUIRE(write(path, 5, own));
                REQUIRE(slurp(path) == text(5));
                if (last) break;
            }
        }
    });
}

namespace {

struct ScenesOnCard {
    Dir d;
    MetronomeNode clock;
    PatternSequencer seq;
    test::FakeSongEngine songs;
    SongScenes scenes{seq, nullptr};
    test::ServicesScope scope{&songs, nullptr, nullptr};
    std::map<std::string, std::set<int>> played;      // by the file they are to be in

    ScenesOnCard() {
        clock.onPrepare(256, 48000);
        clock.setBpm(120.0f);
        seq.attach(&clock);
        seq.resetScenes();
    }
    void open(const char* name) {
        const fs::path dir = d.path / "SONGS" / name;
        fs::create_directories(dir);
        songs.song() = AudioSong{};
        songs.song().dir = dir.string();
        ++songs.generation;
        sweep(2);
    }
    void sweep(int n) { while (n-- > 0) scenes.sweep(d.path.string()); }
    void hit(int pad) {
        const std::string file = scenes.currentFile();
        REQUIRE(seq.addEventTicks(0, 0, (uint8_t)pad, 100));
        seq.markDirty();
        if (!file.empty()) played[file].insert(pad);
        else REQUIRE(songs.scenesSaving == SongSaveState::ScenesNotRead);   // no song's scenes are up, and it says so
        sweep(1);
    }
};

std::set<int> padsIn(const std::string& file)
{
    MetronomeNode clock;
    clock.onPrepare(256, 48000);
    PatternSequencer seq;
    seq.attach(&clock);
    std::set<int> out;
    if (!SequenceStore::load(seq, file)) return out;
    for (uint16_t i = 0; i < seq.eventCount(0); ++i) {
        uint32_t ticks = 0;
        uint8_t pad = 0, vel = 0;
        if (seq.eventAtTicks(0, i, ticks, pad, vel)) out.insert(pad);
    }
    return out;
}

} // namespace

TEST_CASE("whatever fails while songs are changed, each hit is in its song in the end", "[song][scenes][save][steps]")
{
    everyFailure([&](StepCard::Fails how, bool missing) {
        for (int n = 0;; ++n) {
            INFO("fails " << (int)how << (missing ? " missing" : "") << ", step " << n);
            ScenesOnCard s;
            StepCard card(s.d.path.string());
            s.open("a");
            s.hit(1);
            card.failAt(n, how, missing);
            s.hit(2);
            s.open("b");
            s.hit(3);
            s.open("c");
            s.open("a");
            s.hit(4);
            s.open("b");
            s.hit(5);
            const bool past = card.steps() <= n;
            card.heal();
            s.sweep(80);
            REQUIRE(s.songs.scenesSaving == SongSaveState::Saved);
            for (const auto& [file, pads] : s.played) {
                INFO(file);
                REQUIRE(padsIn(file) == pads);
            }
            if (!past) continue;
            const std::string songs = (s.d.path / "SONGS").string();
            CHECK(s.played == std::map<std::string, std::set<int>>{{songs + "/a/sequences.json", {1, 2, 4}},
                                                                   {songs + "/b/sequences.json", {3, 5}}});
            CHECK(n > 40);
            break;
        }
    });
}

TEST_CASE("a save of the open song that fails at any step leaves the next one its file", "[song][save][steps]")
{
    Rig r;
    REQUIRE(r.open("Demo"));
    const auto set = [&](float bpm) {
        { std::lock_guard<std::recursive_mutex> l(r.engine->songMutex()); r.engine->song().bpm = bpm; }
        r.engine->commit();
    };
    const auto onCard = [&] {
        AudioSong s;
        return s.load(r.platform.root + "/Demo") == SongLoad::Loaded ? s.bpm : 0.0f;
    };
    set(100.0f);
    REQUIRE(waitFor([&] { return r.engine->saveState() == SongSaveState::Saved; }));
    StepCard card(r.platform.root);
    int refused = 0;
    for (const StepCard::Fails how : {StepCard::Fails::OnceDone, StepCard::Fails::OutDone}) {
        for (int n = 0; n < 10; ++n) {
            INFO("fails " << (int)how << ", step " << n);
            const float bpm = 101.0f + (float)n;
            card.failAt(n, how, true);
            set(bpm);
            REQUIRE(waitFor([&] { return r.engine->saveState() != SongSaveState::Waiting; }));
            REQUIRE(r.engine->saveState() != SongSaveState::OtherSong);
            refused += r.engine->saveState() == SongSaveState::Failing ? 1 : 0;
            card.heal();
            CHECK(onCard() > 0.0f);
            set(bpm + 0.5f);
            REQUIRE(waitFor([&] { return onCard() == bpm + 0.5f && r.engine->saveState() == SongSaveState::Saved; }));
        }
    }
    CHECK(refused > 8);
    r.engine.reset();                                     // its worker asks the card until then
}

#endif // CROSSPAD_WRAP_STDIO
