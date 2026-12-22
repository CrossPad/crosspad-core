// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>
#include "crosspad/audio/NoteQueue.hpp"
#include "crosspad/sequencer/PatternSequencer.hpp"

#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>

using namespace crosspad;

namespace {
constexpr uint32_t kRate = 48000, kBlock = 128, kBeat = 24000;

NoteEvent note(uint32_t at, uint8_t n) { NoteEvent e; e.at = at; e.note = n; return e; }

/// Renders one block and says at which frame of the render each note began.
struct Heard {
    NoteQueue q;
    std::vector<std::pair<uint32_t, uint8_t>> notes;
    uint32_t at = 0;
    void block(uint32_t frames = kBlock) {
        uint32_t done = 0;
        q.render(at, frames, [&](uint32_t from, uint32_t n) { REQUIRE(from == done); REQUIRE(n > 0); done += n; },
                 [&](const NoteEvent& e) { notes.push_back({at + done, e.note}); });
        REQUIRE(done == frames);
        at += frames;
    }
};
} // namespace

TEST_CASE("NoteQueue: each note at its frame, whatever order they came in", "[notes]") {
    Heard h;
    const uint32_t late = NoteQueue::late();
    h.q.push(note(200, 2), 2);
    h.q.push(note(5, 1), 1);
    h.q.push(note(127, 3), 3);
    h.q.push(note(128, 4), 4);
    h.block();
    REQUIRE(h.notes == std::vector<std::pair<uint32_t, uint8_t>>{{5, 1}, {127, 3}});
    h.block();
    REQUIRE(h.notes.size() == 4);
    REQUIRE(h.notes[2] == std::pair<uint32_t, uint8_t>{128, 4});
    REQUIRE(h.notes[3] == std::pair<uint32_t, uint8_t>{200, 2});
    REQUIRE(NoteQueue::late() == late);

    h.q.push(note(10, 5), 5);           // its frame is long past
    h.block();
    REQUIRE(h.notes.back() == std::pair<uint32_t, uint8_t>{256, 5});
    REQUIRE(NoteQueue::late() == late + 1);
}

TEST_CASE("NoteQueue: an end does not get ahead of its beginning", "[notes]") {
    Heard h;
    h.q.push(note(400, 1), 7);          // the sequencer's, named beforehand
    h.q.push(note(150, 2), 7);          // the same pad let go by a stop
    h.q.push(note(150, 3), 8);          // another pad has nothing to do with it
    for (int i = 0; i < 4; ++i) h.block();
    REQUIRE(h.notes == std::vector<std::pair<uint32_t, uint8_t>>{{150, 3}, {400, 1}, {400, 2}});
}

TEST_CASE("NoteQueue: full, it says so", "[notes]") {
    NoteQueue q;
    for (uint32_t i = 0; i < NoteQueue::kSize; ++i) REQUIRE(q.push(note(i, 0), 0));
    REQUIRE_FALSE(q.push(note(0, 0), 0));
}

TEST_CASE("NoteQueue: many threads, nothing lost", "[notes]") {
    Heard h;
    std::vector<std::thread> players;
    std::atomic<int> left{4};
    for (int t = 0; t < 4; ++t)
        players.emplace_back([&h, &left, t] {
            for (int i = 0; i < 2000; ++i)
                while (!h.q.push(note(0, static_cast<uint8_t>(t)), static_cast<uint8_t>(t))) std::this_thread::yield();
            --left;
        });
    size_t got[4] = {};
    auto take = [&] { h.block(); for (auto& n : h.notes) ++got[n.second]; h.notes.clear(); };
    while (left) take();
    for (auto& p : players) p.join();
    take(); take();
    for (size_t g : got) REQUIRE(g == 2000);
}

TEST_CASE("RenderClock: notes keep their distance", "[notes]") {
    /* A device that takes 256 frames at a time, woken up to 0.3 ms late, and
     * notes at odd moments: each sounds the same time after it was made. */
    for (double ratio : {1.0, 44100.0 / 48000.0}) {
        const auto rate = static_cast<uint32_t>(kRate * ratio);
        RenderClock clock;
        REQUIRE_FALSE(clock.runs());
        const double period = 256e9 / kRate;
        std::srand(7);
        double taken = 0;
        uint64_t rendered = 0;
        double least = 1e9, most = 0;
        for (int pass = 0; pass < 4000; ++pass) {
            const auto now = static_cast<int64_t>(5e9 + pass * period + std::rand() % 300000);
            clock.passBegins(now, 256 * ratio, rate);
            taken += 256 * ratio;
            for (; rendered < taken; rendered += kBlock) clock.blockDone(kBlock);
            clock.passEnds();
            REQUIRE(clock.blockAt() == static_cast<uint32_t>(rendered));
            if (pass < 1000) continue;
            const double made = 5e9 + pass * period + 310000 + std::rand() % static_cast<int>(period - 620000);
            const uint32_t at = clock.liveAt(static_cast<int64_t>(made));
            REQUIRE(static_cast<int32_t>(at - static_cast<uint32_t>(rendered)) >= 0);   // still to be rendered
            const double waits = at * 1e9 / rate - (made - 5e9);
            least = std::min(least, waits);
            most = std::max(most, waits);
        }
        REQUIRE((most - least) * rate / 1e9 < 5);       // frames
        REQUIRE(most < 256e9 / kRate + 128e9 / rate + 1.2e6);
    }
}

namespace {
/// The render and the sequencer as a platform has them: blocks in pairs for a
/// device, a poll now and then between them.
struct Desk {
    MetronomeNode clock;
    PatternSequencer seq;
    struct Hit { uint32_t at; uint8_t pad; bool on; };
    std::vector<Hit> hits;
    std::vector<uint32_t> clicks;      ///< frames of the render a click began at
    int64_t now = 1000000000;
    bool wasQuiet = true;

    explicit Desk(uint32_t lead) {
        clock.onPrepare(kBlock, kRate);
        clock.setBpm(120.0f);
        clock.setLevel(1.0f);
        clock.setLead(lead);
        seq.attach(&clock);
        seq.setSink([](void* ctx, uint8_t pad, uint8_t, bool on) {
            REQUIRE(NoteTime::given());
            static_cast<Desk*>(ctx)->hits.push_back({NoteTime::frame(), pad, on});
        }, this);
        seq.resetScenes();
    }
    void pass() {
        auto& rc = RenderClock::main();
        rc.passBegins(now, 2 * kBlock, kRate);
        now += 2 * kBlock * 1000000000LL / kRate;
        for (int b = 0; b < 2; ++b) {
            std::vector<float> out(kBlock * 2, 0.0f);
            const uint32_t at = rc.blockAt();
            clock.mix(out.data(), kBlock);
            for (uint32_t i = 0; i < kBlock; ++i) {
                /* The tick begins with a sine's zero, its sound a frame on. */
                const bool quiet = out[i * 2] == 0.0f;
                if (!quiet && wasQuiet && (clicks.empty() || at + i - clicks.back() > 2000)) clicks.push_back(at + i - 1);
                wasQuiet = quiet;
            }
            rc.blockDone(kBlock);
        }
        rc.passEnds();
    }
    void run(uint32_t frames) {
        for (uint32_t done = 0; done < frames; done += 2 * kBlock) { seq.poll(); pass(); }
        seq.poll();
    }
};
} // namespace

TEST_CASE("sequencer: with a lead every note is on the click, named before it is rendered", "[seq][notes]") {
    Desk d(700);
    d.seq.setSceneBars(0, 1);
    for (uint32_t b = 0; b < 4; ++b) REQUIRE(d.seq.addEventTicks(0, b * PatternSequencer::kPpq, static_cast<uint8_t>(b), 100));
    d.seq.playback();
    d.run(kBeat * 9);

    std::vector<uint32_t> on;
    for (auto& h : d.hits) if (h.on) on.push_back(h.at);
    REQUIRE(d.clicks.size() >= 8);
    REQUIRE(on.size() >= d.clicks.size());
    for (size_t i = 0; i < d.clicks.size(); ++i) {
        INFO("beat " << i);
        REQUIRE(on[i] == d.clicks[i]);
        REQUIRE(d.hits[0].on);
    }
}

TEST_CASE("sequencer: the lead takes a scene of another length on at the bar", "[seq][notes]") {
    Desk d(1000);
    d.seq.setSceneBars(0, 2);
    REQUIRE(d.seq.addScene());
    d.seq.setSceneBars(1, 1);
    REQUIRE(d.seq.addEventTicks(0, 0, 1, 100));
    REQUIRE(d.seq.addEventTicks(1, 0, 2, 100));
    d.seq.select(0);
    d.seq.playback();
    d.run(kBeat);
    d.seq.select(1);
    d.run(kBeat * 17);
    std::vector<std::pair<uint32_t, int>> on;
    for (auto& h : d.hits) if (h.on) on.push_back({h.at - d.hits[0].at, h.pad});
    REQUIRE(on.size() >= 4);
    REQUIRE(on[0] == std::pair<uint32_t, int>{0, 1});
    REQUIRE(on[1] == std::pair<uint32_t, int>{8 * kBeat, 2});       // two bars of the first
    REQUIRE(on[2] == std::pair<uint32_t, int>{12 * kBeat, 2});      // then one at a time
    REQUIRE(on[3] == std::pair<uint32_t, int>{16 * kBeat, 2});
}

TEST_CASE("sequencer: with a lead a count-in ends on beat one", "[seq][notes]") {
    Desk d(700);
    d.seq.setSceneBars(0, 1);
    REQUIRE(d.seq.addEventTicks(0, 0, 5, 100));
    d.seq.playbackAt(0, 4);
    REQUIRE(d.seq.countInLeft() == 4);
    d.run(kBeat * 6);
    REQUIRE(d.clicks.size() >= 6);
    REQUIRE(d.hits.size() >= 1);
    REQUIRE(d.hits[0].at == d.clicks[4]);
}

TEST_CASE("sequencer: a hit is recorded where it sounds, and not lost at the loop's end", "[seq][notes]") {
    Desk d(700);
    d.seq.setSceneBars(0, 1);
    d.seq.setQuantization(Quantization::Off);
    d.seq.overdub();
    d.run(kBeat);
    const uint32_t start = d.clicks.at(0);

    uint32_t pos = 0; uint8_t pad = 0, vel = 0;
    { const NoteTime::At when(start + kBeat + 777); d.seq.noteIn(1, 100); }
    d.run(kBeat / 2);
    REQUIRE(d.seq.eventCount(0) == 1);
    REQUIRE(d.seq.eventAt(0, 0, pos, pad, vel));
    REQUIRE(pos == kBeat + 777);

    /* Struck 100 frames before the loop comes round, when the clock's own
     * position is round it already: it plays in the pass that follows. */
    auto& rc = RenderClock::main();
    while (static_cast<int32_t>(start + 4 * kBeat - 300 - rc.blockAt()) > 0) { d.seq.poll(); d.pass(); }
    d.seq.poll();
    { const NoteTime::At when(start + 4 * kBeat - 100); d.seq.noteIn(2, 100); }
    d.hits.clear();
    d.run(kBeat * 5);
    REQUIRE(d.seq.eventCount(0) == 2);
    REQUIRE(d.seq.eventAt(0, 1, pos, pad, vel));
    REQUIRE(pos == 4 * kBeat - 100);
    int struck = 0;
    for (auto& h : d.hits) if (h.on && h.pad == 2) { ++struck; REQUIRE(h.at == start + 8 * kBeat - 100); }
    REQUIRE(struck == 1);
}
