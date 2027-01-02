// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include "failing_card.hpp"
#include "fake_file_system.hpp"

#include "crosspad/audio/WavWriter.hpp"
#include "crosspad/kit/PortableKitLoader.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/sampletools/SampleToolsEngine.hpp"
#include "crosspad/sampletools/SliceMath.hpp"
#include "crosspad/song/ISongEngine.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace crosspad;

namespace {

constexpr uint32_t kRate = 44100;
constexpr uint32_t kBlock = 256;

struct FakePlatform final : ISampleToolsPlatform {
    std::string root;
    std::thread worker;
    std::mutex m;
    std::condition_variable cv;
    bool woken = false;
    std::atomic<bool> storage{true};
    /// The worker does not come round while this is on: a card that stalls.
    std::atomic<bool> stall{false};
    /// Ring segments are lent while this is on (and asked for).
    std::atomic<bool> lend{false};
    std::atomic<int> lentOut{0}, freed{0};
    std::vector<int> claims;          // +codec on a claim, -(codec + 1) on a release
    std::mutex claimMutex;

    bool startWorker(void (*entry)(void*), void* arg) override {
        worker = std::thread(entry, arg);
        return true;
    }
    void joinWorker() override { if (worker.joinable()) worker.join(); }
    void wake() override {
        { std::lock_guard<std::mutex> l(m); woken = true; }
        cv.notify_one();
    }
    void waitWake(uint32_t ms) override {
        std::unique_lock<std::mutex> l(m);
        if (ms == UINT32_MAX) cv.wait(l, [&] { return woken; });
        else cv.wait_for(l, std::chrono::milliseconds(ms), [&] { return woken; });
        woken = false;
        l.unlock();
        while (stall.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    void sleepMs(uint32_t ms) override { std::this_thread::sleep_for(std::chrono::milliseconds(ms ? ms : 1)); }
    int64_t nowUs() override {
        return std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    void* allocRingSegment(size_t bytes, uint32_t, bool mayBorrow, bool& lent) override {
        lent = mayBorrow && lend.load();
        if (lent) ++lentOut;
        return std::malloc(bytes);
    }
    void freeRingSegment(void* p) override { ++freed; std::free(p); }
    void* allocScratch(size_t bytes) override { return std::malloc(bytes); }
    bool storageReady() override { return storage.load(); }
    void yieldIo() override {}
    std::string cardRoot() override { return root; }
    bool claimCodec(uint8_t codec, bool on) override {
        std::lock_guard<std::mutex> l(claimMutex);
        claims.push_back(on ? codec : -(codec + 1));
        return true;
    }
    bool fine = false;
    bool fineOverview() const override { return fine; }
    void log(bool, const char*) override {}
};

template <typename F>
bool waitFor(F cond, int ms = 3000) {
    for (int i = 0; i < ms; ++i) {
        if (cond()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return cond();
}

/// A stereo WAV whose frame i is (i, -i) as int16, wrapped.
void writeRamp(const std::string& path, uint32_t frames) {
    WavWriter w;
    REQUIRE(w.open(path.c_str(), kRate, 2));
    std::vector<int16_t> buf(frames * 2);
    for (uint32_t i = 0; i < frames; ++i) {
        buf[i * 2] = (int16_t)i;
        buf[i * 2 + 1] = (int16_t)-(int16_t)i;
    }
    REQUIRE(w.write(buf.data(), frames));
    REQUIRE(w.close());
}

/// A stereo WAV of @p frames at @p value.
void writeFlat(const std::string& path, uint32_t frames, int16_t value) {
    WavWriter w;
    REQUIRE(w.open(path.c_str(), kRate, 2));
    std::vector<int16_t> buf(frames * 2, value);
    REQUIRE(w.write(buf.data(), frames));
    REQUIRE(w.close());
}

/// The samples of a 16-bit WAV's data chunk.
std::vector<int16_t> readWavData(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    REQUIRE(f);
    std::vector<uint8_t> all;
    uint8_t buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) all.insert(all.end(), buf, buf + n);
    std::fclose(f);
    size_t at = 12;
    while (at + 8 <= all.size()) {
        const uint32_t size = all[at + 4] | all[at + 5] << 8 | all[at + 6] << 16 | uint32_t(all[at + 7]) << 24;
        if (std::memcmp(&all[at], "data", 4) == 0) {
            std::vector<int16_t> pcm(size / 2);
            std::memcpy(pcm.data(), &all[at + 8], pcm.size() * 2);
            return pcm;
        }
        at += 8 + size + (size & 1);
    }
    return {};
}

/// A song engine that is already playing, at a position the test moves.
struct PlayingSong final : ISongEngine {
    AudioSong songModel;
    std::recursive_mutex mutex;
    std::atomic<uint32_t> position{0};
    std::atomic<int> plays{0}, stops{0};
    uint32_t spb = 1000;

    bool requestProjects() override { return false; }
    std::vector<std::string> projects() override { return {}; }
    bool requestOpen(const std::string&) override { return false; }
    SongOpState openState() const override { return SongOpState::Ready; }
    AudioSong& song() override { return songModel; }
    std::recursive_mutex& songMutex() override { return mutex; }
    void commit() override {}
    bool requestClips() override { return false; }
    std::vector<ClipInfo> clips() override { return {}; }
    uint32_t listGeneration() const override { return 0; }
    bool bounceScene(uint8_t, uint8_t) override { return false; }
    BounceStatus bounceStatus() override { return {}; }
    void cancelBounce() override {}
    uint32_t framesPerBar() override { return spb; }
    bool play(uint32_t) override { ++plays; return true; }
    void stop() override { ++stops; }
    bool playing() const override { return true; }
    double positionBars() const override { return (double)position.load() / spb; }
    uint32_t positionFrames() const override { return position.load(); }
    uint32_t underruns() const override { return 0; }
    uint32_t openFailures() const override { return 0; }
};

void touch(const fs::path& p) { std::FILE* f = std::fopen(p.string().c_str(), "wb"); REQUIRE(f); std::fclose(f); }

struct Rig {
    FakePlatform platform;
    std::unique_ptr<SampleToolsEngine> tools;
    fs::path dir;

    Rig() {
        dir = fs::temp_directory_path() /
              ("sampletools_" + std::to_string(std::random_device{}()) + "_" +
               std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::remove_all(dir);
        fs::create_directories(dir);
        platform.root = dir.string();
        tools = std::make_unique<SampleToolsEngine>(platform);
        tools->onPrepare(kBlock, kRate);
    }
    ~Rig() { tools.reset(); fs::remove_all(dir); }

    fs::path recDir() const { return dir / "crosspad" / "recordings"; }

    /// Waits for the job asked for and says how it ended.
    ToolJob finished() {
        waitFor([&] { return tools->job() != ToolJob::Busy; }, 10000);
        return tools->job();
    }
};

} // namespace

TEST_CASE("SampleToolsEngine lists the recordings, newest name first", "[sampletools]") {
    Rig r;
    fs::create_directories(r.recDir());
    touch(r.recDir() / "rec_001.wav");
    touch(r.recDir() / "rec_002.WAV");
    touch(r.recDir() / "notes.txt");
    touch(r.recDir() / ".rec_003.wav");
    REQUIRE(r.tools->requestRecordings());
    REQUIRE(r.finished() == ToolJob::Ready);
    const auto recs = r.tools->recordings();
    REQUIRE(recs.size() == 2);
    CHECK(recs[0] == (r.recDir() / "rec_002.WAV").string());
    CHECK(recs[1] == (r.recDir() / "rec_001.wav").string());
}

TEST_CASE("SampleToolsEngine lists a folder: folders, then WAVs, by name", "[sampletools]") {
    Rig r;
    fs::create_directories(r.dir / "b_dir");
    fs::create_directories(r.dir / "A_dir");
    touch(r.dir / "z.wav");
    touch(r.dir / "B.wav");
    touch(r.dir / "x.txt");
    touch(r.dir / ".hidden.wav");

    SECTION("the card's top") {
        REQUIRE(r.tools->requestFolder(r.dir.string()));
        REQUIRE(r.finished() == ToolJob::Ready);
        const CardFolder f = r.tools->folder();
        CHECK(f.path == r.dir.string());
        REQUIRE(f.size() == 4);
        CHECK(f.folders == 2);
        CHECK(std::string(f.name(0)) == "A_dir");
        CHECK(std::string(f.name(1)) == "b_dir");
        CHECK(std::string(f.name(2)) == "B.wav");
        CHECK(std::string(f.name(3)) == "z.wav");
        CHECK_FALSE(f.truncated);
        CHECK(r.tools->jobResult() == r.dir.string());
    }
    SECTION("the recordings folder, not there yet: the card's top") {
        REQUIRE(r.tools->requestFolder(""));
        REQUIRE(r.finished() == ToolJob::Ready);
        CHECK(r.tools->folder().path == r.dir.string());
    }
    SECTION("never above the card") {
        REQUIRE(r.tools->requestFolder((r.dir / "A_dir" / ".." / "..").string()));
        REQUIRE(r.finished() == ToolJob::Ready);
        CHECK(r.tools->folder().path == r.dir.string());
        REQUIRE(r.tools->requestFolder("/somewhere/else"));
        REQUIRE(r.finished() == ToolJob::Ready);
        CHECK(r.tools->folder().path == r.dir.string());
    }
    SECTION("a trailing slash is dropped") {
        REQUIRE(r.tools->requestFolder((r.dir / "A_dir").string() + "/"));
        REQUIRE(r.finished() == ToolJob::Ready);
        CHECK(r.tools->folder().path == (r.dir / "A_dir").string());
        CHECK(r.tools->folder().size() == 0);
    }
    SECTION("no card") {
        r.platform.storage = false;
        REQUIRE(r.tools->requestFolder(r.dir.string()));
        REQUIRE(r.finished() == ToolJob::Failed);
        CHECK(r.tools->jobResult() == "no card");
    }
}

TEST_CASE("SampleToolsEngine stops reading a folder past kMaxEntries", "[sampletools][fs]") {
    test::FakeFileSystem card;
    test::UseFileSystem use(card);
    Rig r;
    const std::string root = r.dir.string();
    card.addDir(root);
    card.addDir(root + "/sub");
    for (size_t i = 0; i < CardFolder::kMaxEntries + 50; ++i) card.addFile(root + "/s" + std::to_string(i) + ".wav");
    REQUIRE(r.tools->requestFolder(root));
    REQUIRE(r.finished() == ToolJob::Ready);
    const CardFolder f = r.tools->folder();
    CHECK(f.truncated);
    CHECK(f.size() == CardFolder::kMaxEntries);
    CHECK(f.folders == 1);
    CHECK(std::string(f.name(0)) == "sub");
    CHECK(card.delivered == (int)CardFolder::kMaxEntries + 1);
}

TEST_CASE("SampleToolsEngine draws a file and its envelope", "[sampletools]") {
    Rig r;
    const std::string wav = (r.dir / "steps.wav").string();
    {
        WavWriter w;
        REQUIRE(w.open(wav.c_str(), kRate, 2));
        std::vector<int16_t> up(4096 * 2, 16000), down(4096 * 2, -16000);
        REQUIRE(w.write(up.data(), 4096));
        REQUIRE(w.write(down.data(), 4096));
        REQUIRE(w.close());
    }
    REQUIRE(r.tools->requestOverview(wav, 0, 0, 4));
    REQUIRE(r.finished() == ToolJob::Ready);
    CHECK(r.tools->jobResult() == wav);
    CHECK(r.tools->jobProgress() == 100);
    const WaveOverview ov = r.tools->overview();
    CHECK(ov.frames == 8192);
    CHECK(ov.start == 0);
    CHECK(ov.end == 8192);
    REQUIRE(ov.lo.size() == 4);
    CHECK(ov.hi[0] == 16000 / 258);
    CHECK(ov.lo[0] == 16000 / 258);
    CHECK(ov.lo[3] == -16000 / 258);
    CHECK(ov.hop == 256);
    CHECK(ov.envelope.size() == 8192 / 256);
    CHECK(ov.envelope.front() > 0);

    REQUIRE(r.tools->requestOverview(wav, 8192, 0, 4));
    REQUIRE(r.finished() == ToolJob::Failed);
    CHECK(r.tools->jobResult() == "empty range");

    REQUIRE(r.tools->requestOverview((r.dir / "none.wav").string(), 0, 0, 4));
    REQUIRE(r.finished() == ToolJob::Failed);
    CHECK(r.tools->jobResult() == "cannot read none.wav");
}

TEST_CASE("SampleToolsEngine adds 16-bit columns for a platform that asks", "[sampletools]") {
    Rig r;
    const std::string wav = (r.dir / "flat.wav").string();
    writeFlat(wav, 4096, 100);   // too quiet for the 8-bit columns
    REQUIRE(r.tools->requestOverview(wav, 0, 0, 8));
    REQUIRE(r.finished() == ToolJob::Ready);
    CHECK(r.tools->overview().lo16.empty());
    CHECK(r.tools->overview().hi16.empty());

    r.platform.fine = true;
    REQUIRE(r.tools->requestOverview(wav, 0, 0, 8));
    REQUIRE(r.finished() == ToolJob::Ready);
    CHECK(r.tools->overview().hi[0] == 0);
    CHECK(r.tools->overview().lo16 == std::vector<int16_t>(8, 100));
    CHECK(r.tools->overview().hi16 == std::vector<int16_t>(8, 100));

    /* More columns than frames: the line through them, with no holes. */
    const std::string step = (r.dir / "step.wav").string();
    {
        WavWriter w;
        REQUIRE(w.open(step.c_str(), kRate, 2));
        const std::vector<int16_t> two = {0, 0, 3000, 3000};
        REQUIRE(w.write(two.data(), 2));
        REQUIRE(w.close());
    }
    REQUIRE(r.tools->requestOverview(step, 0, 0, 16));
    REQUIRE(r.finished() == ToolJob::Ready);
    const WaveOverview ov = r.tools->overview();
    REQUIRE(ov.lo16.size() == 16);
    CHECK(ov.lo16[0] == 0);
    CHECK(ov.hi16[15] == 3000);
    for (size_t c = 1; c < 16; ++c) {
        CHECK(ov.lo16[c] <= ov.hi16[c - 1]);
        CHECK(ov.hi16[c] >= ov.lo16[c - 1]);
    }
}

TEST_CASE("SampleToolsEngine saves a region into the recordings", "[sampletools]") {
    Rig r;
    fs::create_directories(r.dir / "kits");
    const std::string src = (r.dir / "kits" / "ramp.wav").string();
    writeRamp(src, 3000);

    REQUIRE(r.tools->requestSaveRegion(src, 100, 2600));
    REQUIRE(r.finished() == ToolJob::Ready);
    const std::string out = r.tools->jobResult();
    CHECK(out == (r.recDir() / "loop_001.wav").string());
    const auto pcm = readWavData(out);
    REQUIRE(pcm.size() == 2500 * 2);
    for (uint32_t i = 0; i < 2500; ++i) {
        REQUIRE(pcm[i * 2] == (int16_t)(100 + i));
        REQUIRE(pcm[i * 2 + 1] == (int16_t)-(int16_t)(100 + i));
    }

    REQUIRE(r.tools->requestSaveRegion(src, 0, 0));
    REQUIRE(r.finished() == ToolJob::Ready);
    CHECK(r.tools->jobResult() == (r.recDir() / "loop_002.wav").string());
    CHECK(readWavData(r.tools->jobResult()).size() == 3000 * 2);
}

TEST_CASE("SampleToolsEngine renders a pad's copy once", "[sampletools]") {
    Rig r;
    const std::string src = (r.dir / "ramp.wav").string();
    const std::string out = (r.dir / ".fx" / "ramp_r.wav").string();
    writeRamp(src, 2000);

    SampleFx none;
    CHECK_FALSE(r.tools->requestRendered(src, out, none));

    SampleFx rev;
    rev.reverse = true;
    REQUIRE(r.tools->requestRendered(src, out, rev));
    REQUIRE(r.finished() == ToolJob::Ready);
    CHECK(r.tools->jobResult() == out);
    CHECK_FALSE(fs::exists(out + ".tmp"));
    const auto pcm = readWavData(out);
    REQUIRE(pcm.size() == 2000 * 2);
    for (uint32_t i = 0; i < 2000; ++i) REQUIRE(pcm[i * 2] == (int16_t)(1999 - i));

    /* One already there is kept, whatever the source has become. */
    writeFlat(src, 10, 0);
    REQUIRE(r.tools->requestRendered(src, out, rev));
    REQUIRE(r.finished() == ToolJob::Ready);
    CHECK(readWavData(out).size() == 2000 * 2);
}

TEST_CASE("SampleToolsEngine renders into a folder two deep that is not there yet", "[sampletools][fs]") {
    Rig r;
    const std::string src = (r.dir / "ramp.wav").string();
    const std::string out = (r.dir / "hil" / "torture" / "fx_001.wav").string();
    writeRamp(src, 500);
    SampleFx rev;
    rev.reverse = true;
    REQUIRE(r.tools->requestRendered(src, out, rev));
    REQUIRE(r.finished() == ToolJob::Ready);
    CHECK(fs::exists(out));
}

TEST_CASE("SampleToolsEngine transposes a clip and keeps its length", "[sampletools]") {
    Rig r;
    const std::string src = (r.dir / "tone.wav").string();
    const std::string out = (r.dir / "tone_p+12k.wav").string();
    constexpr uint32_t kFrames = 44100;
    {
        std::vector<int16_t> pcm(kFrames * 2);
        for (uint32_t i = 0; i < kFrames; ++i) {
            pcm[i * 2] = pcm[i * 2 + 1] =
                (int16_t)std::lround(12000.0 * std::sin(2.0 * 3.14159265358979323846 * 441.0 * i / 44100.0));
        }
        WavWriter w;
        REQUIRE(w.open(src.c_str(), 44100, 2));
        REQUIRE(w.write(pcm.data(), kFrames));
        REQUIRE(w.close());
    }
    SampleFx fx;
    fx.semitones = 12;
    fx.keepLength = true;
    const int freedBefore = r.platform.freed.load();
    REQUIRE(r.tools->requestRendered(src, out, fx));
    REQUIRE(r.finished() == ToolJob::Ready);
    CHECK_FALSE(fs::exists(out + ".tmp"));
    CHECK_FALSE(fs::exists(out + ".tmp.str"));                // the stretched pass is gone
    CHECK(r.platform.freed.load() == freedBefore + 1);             // and its working memory given back
    const auto pcm = readWavData(out);
    REQUIRE(pcm.size() == kFrames * 2);                       // as long as it was
    /* An octave up: twice the rising zero crossings over the middle. */
    int crossings = 0;
    for (uint32_t i = 11025; i < 33075; ++i) crossings += pcm[(i - 1) * 2] < 0 && pcm[i * 2] >= 0;
    CHECK(crossings >= 435);
    CHECK(crossings <= 447);                                  // 882 Hz over 0.5 s: 441
}

TEST_CASE("SampleToolsEngine writes slices out as a Slice kit: one WAV, a region a pad", "[sampletools][slice]") {
    Rig r;
    PortableKitLoader loader(r.dir.string());
    loader.kits().reserve(PortableKitLoader::kSpareKits);
    IKitManager* before = getPlatformServices().kitManager;
    getPlatformServices().kitManager = &loader;

    fs::create_directories(r.dir / "crosspad");     // the kits' folder is made, not its parent
    const std::string src = (r.dir / "loop.wav").string();
    writeFlat(src, 4000, 20000);
    SliceKit kit;
    kit.source = src;
    kit.name = "Chops";
    kit.starts = {3000, 0, 1000};
    kit.end = 0;
    kit.bpm = 120;
    kit.attackMs = 7;
    kit.semitones = -2;

    CHECK_FALSE(r.tools->requestExportKit(SliceKit{src, "bad/name", {0}, 0, 0, 0, 0}));
    REQUIRE(r.tools->requestExportKit(kit));
    const ToolJob exported = r.finished();
    INFO(r.tools->jobResult());
    REQUIRE(exported == ToolJob::Ready);
    CHECK(r.tools->jobResult() == "Chops");

    const fs::path kitDir = r.dir / "crosspad" / "slicer" / "Chops";   // the SLICE list's folder
    /* The loop once, as it is -- no attack, no pitch written into it. */
    CHECK(readWavData((kitDir / "SAMPLES" / "loop.wav").string()).size() == 4000 * 2);
    CHECK_FALSE(fs::exists(kitDir / "SAMPLES" / "1.wav"));
    REQUIRE(fs::exists(kitDir / "kit.json"));
    REQUIRE(loader.getKitCount() == 1);
    const KitInfo* listed = loader.getKit(0);
    CHECK(listed->name == "Chops");
    CHECK(listed->path == "/crosspad/slicer/Chops/kit.json");
    CHECK(listed->engine == KitEngine::Slice);
    CHECK(listed->pitch == -2);
    CHECK(listed->bpm == (uint16_t)std::lround(120.0 * SliceMath::pitchRatio(-2)));
    KitInfo full("/crosspad/slicer/Chops/kit.json");
    REQUIRE(loader.readKitCopy(listed->path, full));
    const uint32_t want[3][2] = {{0, 1000}, {1000, 3000}, {3000, 4000}};
    for (int p = 0; p < 3; ++p) {
        REQUIRE(full.pads[p].samples.size() == 1);
        CHECK(full.pads[p].samples[0].sample == "loop.wav");
        CHECK(full.pads[p].samples[0].start == want[p][0]);
        CHECK(full.pads[p].samples[0].end == want[p][1]);
        CHECK(full.pads[p].attack == 7);
    }
    CHECK(full.pads[3].samples.empty());

    REQUIRE(r.tools->requestExportKit(kit));
    REQUIRE(r.finished() == ToolJob::Failed);
    CHECK(r.tools->jobResult() == "a kit called Chops is already on the card");

    getPlatformServices().kitManager = before;
}

TEST_CASE("SampleToolsEngine records the selected input to a take", "[sampletools]") {
    Rig r;
    REQUIRE(r.tools->selectInput(RecInput::Line));
    CHECK(r.platform.claims == std::vector<int>{1});
    CHECK(r.tools->wantsCodec(1));
    CHECK_FALSE(r.tools->wantsCodec(0));
    CHECK_FALSE(r.tools->inputAvailable(RecInput::Usb));

    REQUIRE(r.tools->startRecording());
    REQUIRE(waitFor([&] { return !r.tools->recStatus().file.empty(); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));   // armed just after the file is named
    std::vector<int16_t> line(kBlock * 2, 1234), mics(kBlock * 2, -999);
    constexpr int kBlocks = 40;
    for (int b = 0; b < kBlocks; ++b) {
        r.tools->rtBlockBegin();
        r.tools->rtInput(0, mics.data(), kBlock);      // not the input selected
        r.tools->rtInput(1, line.data(), kBlock);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    float l = 0, rr = 0;
    r.tools->peaks(l, rr);
    CHECK(l == 1234.0f / 32768.0f);
    r.tools->stopRecording();
    REQUIRE(waitFor([&] { return !r.tools->recStatus().recording; }));
    const RecStatus st = r.tools->recStatus();
    CHECK(st.error.empty());
    CHECK(st.frames == kBlocks * kBlock);
    CHECK(st.file == (r.recDir() / "rec_001.wav").string());
    const auto pcm = readWavData(st.file);
    REQUIRE(pcm.size() == kBlocks * kBlock * 2);
    CHECK(std::all_of(pcm.begin(), pcm.end(), [](int16_t s) { return s == 1234; }));

    r.tools->releaseInput();
    CHECK(r.platform.claims == std::vector<int>{1, -2});
    CHECK_FALSE(r.tools->wantsCodec(1));
}

TEST_CASE("SampleToolsEngine records the mics and the line-in summed, both ADCs held", "[sampletools]") {
    Rig r;
    REQUIRE(r.tools->selectInput(RecInput::MicLine));
    CHECK(r.platform.claims == std::vector<int>{0, 1});
    CHECK(r.tools->wantsCodec(0));
    CHECK(r.tools->wantsCodec(1));

    REQUIRE(r.tools->startRecording());
    REQUIRE(waitFor([&] { return !r.tools->recStatus().file.empty(); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));   // armed just after the file is named
    std::vector<int16_t> mics(kBlock * 2, 1000), line(kBlock * 2, 234), loud(kBlock * 2, 30000);
    constexpr int kBlocks = 20;
    for (int b = 0; b < kBlocks; ++b) {
        r.tools->rtBlockBegin();
        r.tools->rtInput(0, b == kBlocks - 1 ? loud.data() : mics.data(), kBlock);
        r.tools->rtInput(1, b == kBlocks - 1 ? loud.data() : line.data(), kBlock);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    /* A block whose line-in was never read: the mics alone, at the next block. */
    r.tools->rtBlockBegin();
    r.tools->rtInput(0, mics.data(), kBlock);
    r.tools->rtBlockBegin();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    r.tools->stopRecording();
    REQUIRE(waitFor([&] { return !r.tools->recStatus().recording; }));
    const RecStatus st = r.tools->recStatus();
    CHECK(st.error.empty());
    CHECK(st.frames == (kBlocks + 1) * kBlock);
    const auto pcm = readWavData(st.file);
    REQUIRE(pcm.size() == (size_t)(kBlocks + 1) * kBlock * 2);
    const size_t blk = kBlock * 2;
    CHECK(std::all_of(pcm.begin(), pcm.begin() + (long)((kBlocks - 1) * blk), [](int16_t v) { return v == 1234; }));
    CHECK(std::all_of(pcm.begin() + (long)((kBlocks - 1) * blk), pcm.begin() + (long)(kBlocks * blk),
                      [](int16_t v) { return v == 32767; }));     // clipped, not wrapped
    CHECK(std::all_of(pcm.begin() + (long)(kBlocks * blk), pcm.end(), [](int16_t v) { return v == 1000; }));

    r.tools->releaseInput();
    CHECK(r.platform.claims == std::vector<int>{0, 1, -1, -2});
}

TEST_CASE("SampleToolsEngine records the pads bus, clipped to int16", "[sampletools]") {
    Rig r;
    REQUIRE(r.tools->selectInput(RecInput::Pads));
    CHECK(r.platform.claims.empty());
    REQUIRE(r.tools->startRecording());
    REQUIRE(waitFor([&] { return !r.tools->recStatus().file.empty(); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::vector<float> bus(kBlock * 2, 2.0f);
    for (int b = 0; b < 4; ++b) r.tools->rtBus(bus.data(), kBlock);
    r.tools->stopRecording();
    REQUIRE(waitFor([&] { return !r.tools->recStatus().recording; }));
    const auto pcm = readWavData(r.tools->recStatus().file);
    REQUIRE(pcm.size() == 4 * kBlock * 2);
    CHECK(pcm.front() == 32767);
}

namespace {
/// The real file system, each question to it as slow as a folder full of takes makes it.
struct SlowFileSystem final : IFileSystem {
    IFileSystem& in;
    std::atomic<int> stats{0};
    explicit SlowFileSystem(IFileSystem& fs) : in(fs) {}
    void crawl() { std::this_thread::sleep_for(std::chrono::milliseconds(60)); }
    bool list(const char* d, EntryFn each, void* ctx) override { crawl(); return in.list(d, each, ctx); }
    FsStat stat(const char* p, FileStat* o) override { ++stats; crawl(); return in.stat(p, o); }
    bool makeDir(const char* p) override { crawl(); return in.makeDir(p); }
    bool remove(const char* p) override { return in.remove(p); }
    bool removeDir(const char* p) override { return in.removeDir(p); }
    bool rename(const char* a, const char* b) override { return in.rename(a, b); }
    int openRead(const char* p) override { return in.openRead(p); }
    long read(int fd, void* d, size_t n) override { return in.read(fd, d, n); }
    bool seek(int fd, uint32_t o) override { return in.seek(fd, o); }
    void close(int fd) override { in.close(fd); }
};
} // namespace

TEST_CASE("SampleToolsEngine hears a take from its start, however slow the card", "[sampletools][fs]") {
    Rig r;
    fs::create_directories(r.recDir());
    for (int i = 1; i <= 120; ++i) {
        char name[32];
        std::snprintf(name, sizeof name, "rec_%03d.wav", i);
        touch(r.recDir() / name);
    }
    touch(r.recDir() / "rec_119_CLEAN.wav");
    SlowFileSystem slow(getFileSystem());
    test::UseFileSystem use(slow);
    REQUIRE(r.tools->selectInput(RecInput::Line));
    for (int take = 0; take < 2; ++take) {
        slow.stats = 0;
        REQUIRE(r.tools->startRecording());
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(r.tools->recStatus().file.empty());         // the card is still being asked
        std::vector<int16_t> line(kBlock * 2, 1234);
        for (int b = 0; b < 10; ++b) r.tools->rtInput(1, line.data(), kBlock);
        r.tools->stopRecording();
        for (int b = 0; b < 10; ++b) r.tools->rtInput(1, line.data(), kBlock);   // after the stop: not in it
        REQUIRE(waitFor([&] { return !r.tools->recStatus().recording; }));
        const RecStatus st = r.tools->recStatus();
        CHECK(st.error.empty());
        CHECK(st.frames == 10 * kBlock);
        CHECK(st.file == (r.recDir() / (take ? "rec_122.wav" : "rec_121.wav")).string());
        CHECK(slow.stats.load() <= 4);
    }
}

TEST_CASE("SampleToolsEngine leaves no file for a take that got nothing", "[sampletools]") {
    Rig r;
    REQUIRE(r.tools->selectInput(RecInput::Line));
    REQUIRE(r.tools->startRecording());
    REQUIRE(waitFor([&] { return !r.tools->recStatus().file.empty(); }));
    const std::string file = r.tools->recStatus().file;
    r.tools->stopRecording();                       // no block came in
    REQUIRE(waitFor([&] { return !r.tools->recStatus().recording; }));
    const RecStatus st = r.tools->recStatus();
    CHECK(st.error.empty());
    CHECK(st.frames == 0);
    CHECK(st.file.empty());                         // nothing to open
    CHECK_FALSE(fs::exists(file));
}

TEST_CASE("SampleToolsEngine fails a take with no card", "[sampletools]") {
    Rig r;
    r.platform.storage = false;
    REQUIRE(r.tools->selectInput(RecInput::Mic));
    REQUIRE(r.tools->startRecording());
    REQUIRE(waitFor([&] { return !r.tools->recStatus().recording; }));
    CHECK(r.tools->recStatus().error == "no card");
    CHECK_FALSE(r.tools->startRecordingWithSong(1));   // no song engine here
}

TEST_CASE("SampleToolsEngine auditions a region on its channel", "[sampletools]") {
    Rig r;
    const std::string src = (r.dir / "ramp.wav").string();
    writeRamp(src, 3000);
    REQUIRE(r.tools->preview(src, 1000, 2000, false));
    CHECK(r.tools->previewing());

    std::vector<float> out(kBlock * 2);
    std::vector<float> heard;
    REQUIRE(waitFor([&] {
        std::fill(out.begin(), out.end(), 0.0f);
        r.tools->mix(out.data(), kBlock);
        heard.insert(heard.end(), out.begin(), out.end());
        return !r.tools->previewing();
    }));
    /* The ring primes before anything is heard; what is heard is the region. */
    const auto first = std::find_if(heard.begin(), heard.end(), [](float s) { return s != 0.0f; });
    REQUIRE(first != heard.end());
    const size_t at = (size_t)(first - heard.begin());
    REQUIRE(heard.size() >= at + 1000 * 2);
    for (uint32_t i = 0; i < 1000; ++i) REQUIRE(heard[at + i * 2] == (float)(int16_t)(1000 + i) / 32768.0f);
}

TEST_CASE("SampleToolsEngine records on lent memory and ends the take when it is reclaimed", "[sampletools]") {
    Rig r;
    r.platform.lend = true;                         // a kit holds the platform's memory
    REQUIRE(r.tools->selectInput(RecInput::Line));
    REQUIRE(r.tools->startRecording());
    REQUIRE(waitFor([&] { return !r.tools->recStatus().file.empty(); }));
    REQUIRE(r.platform.lentOut.load() > 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));   // armed just after the file is named
    std::vector<int16_t> line(kBlock * 2, 777);
    constexpr int kBlocks = 20;
    for (int b = 0; b < kBlocks; ++b) {
        r.tools->rtBlockBegin();
        r.tools->rtInput(1, line.data(), kBlock);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const int freedBefore = r.platform.freed.load();
    r.tools->reclaimLentRing();                     // another kit: the memory goes back
    REQUIRE(waitFor([&] { return !r.tools->recStatus().recording; }));
    CHECK(r.platform.freed.load() > freedBefore);
    const RecStatus st = r.tools->recStatus();
    CHECK(st.error.empty());
    CHECK(st.frames == kBlocks * kBlock);           // written out, ending at the reclaim
    REQUIRE(fs::exists(st.file));
    CHECK(readWavData(st.file).size() == kBlocks * kBlock * 2);
}

TEST_CASE("SampleToolsEngine gives a lent preview ring back", "[sampletools]") {
    Rig r;
    r.platform.lend = true;
    const std::string src = (r.dir / "long.wav").string();
    writeFlat(src, 20000, 100);
    REQUIRE(r.tools->preview(src, 0, 0, true));
    REQUIRE(waitFor([&] { return r.platform.lentOut.load() > 0; }));
    std::vector<float> out(kBlock * 2);
    r.tools->mix(out.data(), kBlock);
    const int freedBefore = r.platform.freed.load();
    r.tools->reclaimLentRing();
    CHECK_FALSE(r.tools->previewing());
    CHECK(r.platform.freed.load() > freedBefore);
}

TEST_CASE("SampleToolsEngine passes a handoff once", "[sampletools]") {
    Rig r;
    std::string f;
    uint32_t a = 0, b = 0;
    CHECK_FALSE(r.tools->takeHandoff(f, a, b));
    r.tools->setHandoff("/x.wav", 10, 20);
    REQUIRE(r.tools->takeHandoff(f, a, b));
    CHECK(f == "/x.wav");
    CHECK(a == 10);
    CHECK(b == 20);
    CHECK_FALSE(r.tools->takeHandoff(f, a, b));
}

TEST_CASE("SampleToolsEngine brings a sample up to a peak, as a copy", "[sampletools]") {
    Rig r;
    const std::string src = (r.dir / "quiet.wav").string();
    const std::string out = (r.dir / ".fx" / "quiet_n.wav").string();
    fs::create_directories(r.dir / ".fx");
    writeFlat(src, 3000, 8192);

    CHECK_FALSE(r.tools->requestNormalized(src, out, 0.0f));
    CHECK_FALSE(r.tools->requestNormalized(src, out, 1.5f));
    CHECK_FALSE(r.tools->requestNormalized("", out, 1.0f));

    REQUIRE(r.tools->requestNormalized(src, out, 1.0f));
    REQUIRE(r.finished() == ToolJob::Ready);
    CHECK(r.tools->jobResult() == out);
    CHECK_FALSE(fs::exists(out + ".tmp"));
    const auto pcm = readWavData(out);
    REQUIRE(pcm.size() == 3000 * 2);
    CHECK(std::all_of(pcm.begin(), pcm.end(), [](int16_t s) { return s >= 32766; }));

    /* One already there is kept. */
    writeFlat(src, 10, 100);
    REQUIRE(r.tools->requestNormalized(src, out, 1.0f));
    REQUIRE(r.finished() == ToolJob::Ready);
    CHECK(readWavData(out).size() == 3000 * 2);

    /* Never turned down: a file at the peak is its own answer, nothing written. */
    const std::string loud = (r.dir / "loud.wav").string();
    const std::string loudOut = (r.dir / ".fx" / "loud_n.wav").string();
    writeFlat(loud, 500, 30000);
    REQUIRE(r.tools->requestNormalized(loud, loudOut, 0.5f));
    REQUIRE(r.finished() == ToolJob::Ready);
    CHECK(r.tools->jobResult() == loud);
    CHECK_FALSE(fs::exists(loudOut));

    const std::string silent = (r.dir / "silent.wav").string();
    writeFlat(silent, 500, 0);
    REQUIRE(r.tools->requestNormalized(silent, (r.dir / ".fx" / "silent_n.wav").string(), 1.0f));
    REQUIRE(r.finished() == ToolJob::Failed);
    CHECK(r.tools->jobResult() == "the sample is silent");
}

TEST_CASE("SampleToolsEngine takes into a song already playing from its next bar line", "[sampletools][song]") {
    Rig r;
    PlayingSong song;
    ISongEngine* before = getPlatformServices().songEngine;
    getPlatformServices().songEngine = &song;

    REQUIRE(r.tools->selectInput(RecInput::Line));
    REQUIRE(r.tools->startRecordingWithSong(0));
    REQUIRE(waitFor([&] { return !r.tools->recStatus().file.empty(); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));   // armed just after the file is named

    /* The song is 100 frames short of bar 1 when the first block begins, so
     * frame 0 of the take is input frame 100. */
    constexpr uint32_t kSongAtStart = 900;
    constexpr uint32_t kIntoBlock = 100;
    constexpr int kBlocks = 40;
    std::vector<int16_t> line(kBlock * 2);
    std::vector<float> bus(kBlock * 2, 0.0f);
    for (int b = 0; b < kBlocks; ++b) {
        for (uint32_t i = 0; i < kBlock; ++i) line[i * 2] = line[i * 2 + 1] = (int16_t)(b * kBlock + i);
        r.tools->rtBlockBegin();
        r.tools->rtInput(1, line.data(), kBlock);
        song.position = kSongAtStart + (uint32_t)(b + 1) * kBlock;
        r.tools->rtBus(bus.data(), kBlock);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    r.tools->stopRecording();
    REQUIRE(waitFor([&] { return !r.tools->recStatus().recording; }));
    const RecStatus st = r.tools->recStatus();
    CHECK(st.error.empty());
    CHECK(st.fromBar == 1);
    CHECK(song.plays == 0);                          // the song was left playing, not restarted
    const auto pcm = readWavData(st.file);
    REQUIRE(pcm.size() == (kBlocks * kBlock - kIntoBlock) * 2);
    CHECK(pcm[0] == (int16_t)kIntoBlock);
    CHECK(pcm[pcm.size() - 1] == (int16_t)(kBlocks * kBlock - 1));

    getPlatformServices().songEngine = before;
}

TEST_CASE("SampleToolsEngine never records over a take the card would not answer for", "[sampletools][save]") {
    Rig r;
    fs::create_directories(r.recDir());
    const std::string mine = (r.recDir() / "rec_001.wav").string();
    writeFlat(mine, 1000, 77);
    test::FailingCard card;
    test::UseFileSystem use(card);
    card.failStat(mine);
    REQUIRE(r.tools->selectInput(RecInput::Line));
    REQUIRE(r.tools->startRecording());
    REQUIRE(waitFor([&] { return !r.tools->recStatus().file.empty(); }));
    CHECK(r.tools->recStatus().file == (r.recDir() / "rec_002.wav").string());
    r.tools->stopRecording();
    REQUIRE(waitFor([&] { return !r.tools->recStatus().recording; }));
    CHECK(readWavData(mine) == std::vector<int16_t>(2000, 77));
    r.tools.reset();
}

TEST_CASE("SampleToolsEngine never writes slices into a kit the card would not answer for", "[sampletools][slice][save]") {
    Rig r;
    const fs::path kitDir = r.dir / "crosspad" / "slicer" / "Chops";
    fs::create_directories(kitDir / "SAMPLES");
    const std::string mine = (kitDir / "SAMPLES" / "loop.wav").string();
    writeFlat(mine, 1000, 77);
    const std::string src = (r.dir / "loop.wav").string();
    writeFlat(src, 4000, 20000);
    test::FailingCard card;
    test::UseFileSystem use(card);
    card.failStat(kitDir.string());
    SliceKit kit;
    kit.source = src;
    kit.name = "Chops";
    kit.starts = {0, 1000};
    REQUIRE(r.tools->requestExportKit(kit));
    CHECK(r.finished() == ToolJob::Failed);
    CHECK(readWavData(mine) == std::vector<int16_t>(2000, 77));
    CHECK_FALSE(fs::exists(kitDir / "kit.json"));
    r.tools.reset();
}

TEST_CASE("SampleToolsEngine keeps a take up to where the card fell behind", "[sampletools][save]") {
    Rig r;
    REQUIRE(r.tools->selectInput(RecInput::Line));
    REQUIRE(r.tools->startRecording());
    REQUIRE(waitFor([&] { return !r.tools->recStatus().file.empty(); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));   // armed just after the file is named
    r.platform.stall = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(150));  // the worker is in its wait by now
    /* 100 blocks more than the ring's 65536 frames: each block its own number. */
    std::vector<int16_t> line(kBlock * 2);
    for (int b = 0; b < 356; ++b) {
        std::fill(line.begin(), line.end(), int16_t(b + 1));
        r.tools->rtBlockBegin();
        r.tools->rtInput(1, line.data(), kBlock);
    }
    r.platform.stall = false;
    REQUIRE(waitFor([&] { return !r.tools->recStatus().recording; }));
    const RecStatus st = r.tools->recStatus();
    CHECK(st.error.rfind("card too slow, kept 0:01", 0) == 0);
    const std::string file = (r.recDir() / "rec_001.wav").string();
    REQUIRE(fs::exists(file));
    const std::vector<int16_t> pcm = readWavData(file);
    CHECK(pcm.size() / 2 >= 65536 - kBlock);
    bool inOrder = !pcm.empty();
    for (size_t i = 0; i < pcm.size() && inOrder; ++i) inOrder = pcm[i] == int16_t(i / 2 / kBlock + 1);
    CHECK(inOrder);
}
