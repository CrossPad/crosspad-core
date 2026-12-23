// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "crosspad/live/BoardModel.hpp"
#include "crosspad/live/StateFeed.hpp"

#include <random>
#include <vector>

using namespace crosspad::live;
using Catch::Approx;

namespace {
uint32_t g_tick = 0;
uint32_t clockNow() { return g_tick; }

/// Everything the feed has to say at @p ms, into the model.
int pump(StateFeed& f, BoardModel& m, uint32_t ms)
{
    uint8_t b[kMaxFrame];
    int n = 0;
    while (const size_t len = f.next(b, ms)) { CHECK(m.apply(b, len)); ++n; REQUIRE(n < 100); }
    return n;
}

void putAll(StateFeed& f, const Transport& t = {})
{
    f.put(t, 0); f.put(Song{}, 0); f.put(Kit{}, 0); f.put(Work{}, 0);
    f.put(Leds{}, 0); f.put(Meters{}, 0); f.put(Device{}, 0); f.put(Place{}, 0);
}
} // namespace

TEST_CASE("live: a section comes back as it went", "[live]")
{
    uint8_t b[kMaxPayload];
    Transport t;
    t.seqState = 4; t.scene = 5; t.sceneBars = 2; t.bpm = 92.5f; t.progress = 0.25f;
    t.playing = true; t.bars = 12.625; t.loopFrom = 4; t.loopTo = 8; t.slot = 2; t.queued = -1; t.click = true;
    Transport t2;
    REQUIRE(decode(b, encode(t, b), t2));
    CHECK(t2.scene == 5); CHECK(t2.bpm == Approx(92.5f)); CHECK(t2.bars == Approx(12.625));
    CHECK(t2.loopTo == 8); CHECK(t2.slot == 2); CHECK(t2.queued == -1); CHECK(t2.click);

    Kit k{"/crosspad/kits/Żółty/kit.json", "Żółty", true, 40, true}, k2;
    REQUIRE(decode(b, encode(k, b), k2));
    CHECK(k2.path == k.path); CHECK(k2.name == k.name); CHECK(k2.loading); CHECK(k2.progress == 40); CHECK(k2.edited);

    Work w; w.freeze[3] = 2; w.recording = true; w.recFrames = 44100; w.subject = "/RECORDINGS/a.wav";
    Work w2;
    REQUIRE(decode(b, encode(w, b), w2));
    CHECK(w2.freeze[3] == 2); CHECK(w2.recFrames == 44100); CHECK(w2.subject == w.subject);

    Leds l; l.rgb[15][2] = 200;
    Leds l2;
    REQUIRE(decode(b, encode(l, b), l2));
    CHECK(l2.rgb[15][2] == 200);

    Device d; d.kit = "full"; d.version = "1.3.0"; d.usb = 2; d.card = true; d.cardId = 0xDEADBEEF; d.topBar = false;
    Device d2;
    REQUIRE(decode(b, encode(d, b), d2));
    CHECK(d2.kit == "full"); CHECK(d2.cardId == 0xDEADBEEF); CHECK_FALSE(d2.topBar);
}

TEST_CASE("live: what is cut off or out of range is refused and changes nothing", "[live]")
{
    uint8_t b[kMaxPayload];
    Kit k{"/crosspad/kits/A/kit.json", "A", false, 0};
    const size_t n = encode(k, b);
    for (size_t i = 0; i < n; ++i) {
        Kit out{"kept", "kept", false, 0};
        CHECK_FALSE(decode(b, i, out));
        CHECK(out.name == "kept");
    }
    Kit up{"/crosspad/../../etc/passwd", "x", false, 0}, out;
    CHECK_FALSE(decode(b, encode(up, b), out));

    /* Longer than this reader knows: a newer CrossPad. */
    const size_t m = encode(Song{"a", 2, 7}, b);
    b[m] = 99;
    Song s;
    CHECK(decode(b, m + 1, s));
    CHECK(s.revision == 7);
}

TEST_CASE("live: where an app is comes back as it went, and a longer one is refused", "[live]")
{
    uint8_t b[kMaxPayload];
    Place p; p.app = "Kit selector"; p.under = "Sampler"; p.bar = 1; p.size = Place::kMaxBytes;
    for (size_t i = 0; i < p.size; ++i) p.bytes[i] = (uint8_t)(i * 7);
    Place back;
    const size_t n = encode(p, b);
    REQUIRE(decode(b, n, back));
    CHECK(back == p);
    CHECK_FALSE(decode(b, n - 1, back));
    b[1 + 1 + p.app.size() + 1 + p.under.size() + 1] = Place::kMaxBytes + 1;
    CHECK_FALSE(decode(b, n, back));
    CHECK(back == p);
}

TEST_CASE("live: a section of a newer firmware is passed over, without a gap", "[live]")
{
    BoardModel m;
    uint8_t p[kMaxPayload], f[kMaxFrame];
    const Song song;
    const size_t n = encode(song, p);
    CHECK(m.apply(f, frame(f, Section::Song, 0, 1, p, n)));
    CHECK(m.apply(f, frame(f, (Section)(kSections + 1), 1, 2, p, n)));
    CHECK(m.apply(f, frame(f, Section::Song, 2, 3, p, n)));
    CHECK_FALSE(m.takeGap());
    CHECK(m.stats().bad == 0);
}

TEST_CASE("live: a name that is not UTF-8 is shown with question marks", "[live]")
{
    uint8_t b[kMaxPayload];
    Kit out;
    const Kit k{"/crosspad/kits/\xE2\x82/kit.json", "\xC5\xBB\xF3\xB3ty \xC0\xAF \xE2\x82\xAC", false, 0};
    REQUIRE(decode(b, encode(k, b), out));
    CHECK(out.path == "/crosspad/kits/?" "?/kit.json");
    CHECK(out.name == "\xC5\xBB??ty ?? \xE2\x82\xAC");
}

TEST_CASE("live: rubbish never gets through", "[live]")
{
    std::mt19937 rnd(7);
    BoardModel m;
    m.setClock(clockNow);
    uint8_t p[kMaxPayload], f[kMaxFrame];
    Transport t; t.playing = true; t.bpm = 120; t.songBpm = 120;
    for (int i = 0; i < 20000; ++i) {
        size_t n = frame(f, (Section)(1 + rnd() % kSections), rnd() % kSeqSpan, rnd(), p, encode(t, p));
        for (int k = 0; k < 4; ++k) f[rnd() % n] = (uint8_t)rnd();
        n = rnd() % (n + 1);
        m.apply(f, n);
        const Transport got = m.transport();
        REQUIRE(got.bars >= 0.0);
        REQUIRE(got.progress >= 0.0f);
        REQUIRE(got.progress <= 1.0f);
        REQUIRE(m.kit().path.find("..") == std::string::npos);
    }
}

TEST_CASE("live: the feed sends what changed, and everything when asked", "[live]")
{
    StateFeed f;
    BoardModel m;
    putAll(f);
    CHECK_FALSE(m.live());
    CHECK(pump(f, m, 1000) == kSections);
    CHECK(m.live());
    putAll(f);
    CHECK(pump(f, m, 2000) == 0);
    f.put(Kit{"/crosspad/kits/B/kit.json", "B", false, 0}, 10);
    CHECK(pump(f, m, 3000) == 1);
    CHECK(m.kit().name == "B");
    f.again();
    CHECK(pump(f, m, 4000) == kSections);
    CHECK(m.stats().gaps == 0);
}

TEST_CASE("live: a frame lost is a gap to ask about once", "[live]")
{
    StateFeed f;
    BoardModel m;
    putAll(f);
    pump(f, m, 1000);
    uint8_t b[kMaxFrame];
    f.put(Song{"one", 2, 1}, 0);
    REQUIRE(f.next(b, 2000));            // lost
    f.put(Kit{"", "K", false, 0}, 0);
    pump(f, m, 3000);
    CHECK(m.takeGap());
    CHECK_FALSE(m.takeGap());
    f.again();
    pump(f, m, 5000);
    CHECK(m.song().name == "one");
}

TEST_CASE("live: a position runs on at the tempo and stands when the CrossPad is gone", "[live]")
{
    StateFeed f;
    BoardModel m;
    m.setClock(clockNow);
    Transport t;
    t.playing = true; t.bpm = 120; t.songBpm = 120; t.bars = 2.0;
    f.put(t, 1000);
    g_tick = 1000;
    pump(f, m, 1000);
    CHECK(m.transport().bars == Approx(2.0));
    g_tick = 1500;                          // half a second: a quarter of a bar
    CHECK(m.transport().bars == Approx(2.25));
    g_tick = 60000;
    CHECK(m.transport().bars <= 2.6);       // no more than a second past the last word
    t.loopFrom = 1; t.loopTo = 2; t.bars = 1.9;
    f.put(t, 60000);
    pump(f, m, 60000);
    g_tick = 60400;
    CHECK(m.transport().bars == Approx(1.1));
}
