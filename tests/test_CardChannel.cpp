// The card channel: a CrossPad's card read by the computer that shows it (crosspad/live/CardWire.hpp).
#include <catch2/catch_all.hpp>

#include "crosspad/live/CardServer.hpp"
#include "crosspad/util/Crc32.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <thread>

namespace fs = std::filesystem;
using namespace crosspad::live;

namespace {

struct Card {
    fs::path root = fs::temp_directory_path() / ("card_" + std::to_string(std::random_device{}()));
    Card() { fs::create_directories(root); }
    ~Card() { std::error_code ec; fs::remove_all(root, ec); }
    std::string at(const std::string& p) const { return root.string() + p; }
    std::string put(const std::string& p, const std::string& text)
    {
        fs::create_directories(fs::path(at(p)).parent_path());
        std::ofstream(at(p), std::ios::binary) << text;
        return text;
    }
};

/// The worker and the port on one thread: waiting for room sends what is there.
struct Wire {
    static Wire*& self() { static Wire* w = nullptr; return w; }
    CardServer server;
    std::vector<CardFrame> got;
    explicit Wire(const Card& c, const std::string& help = "") : server(c.root.string().c_str(), [] { self()->pump(); }, help.c_str()) { self() = this; REQUIRE(server.start()); }
    void pump()
    {
        uint8_t b[kCardFrame];
        while (const size_t n = server.next(b)) {
            CardFrame f;
            REQUIRE(parseCard(b, n, f));
            got.push_back(f);
        }
    }
    void run() { while (server.work()) {} pump(); }
    void ask(CardMessage m, unsigned id, const uint8_t* p, size_t n)
    {
        uint8_t b[kCardFrame];
        server.onFrame(b, cardFrame(b, m, id, p, n));
        got.clear();
        run();
    }
    CardDone get(const std::string& path, uint32_t from, uint32_t length, std::string& bytes)
    {
        uint8_t p[kCardPayload];
        ask(CardMessage::Get, 77, p, encodeGet(p, from, length, path));
        CardDone d;
        d.status = CardStatus::Busy;
        for (const CardFrame& f : got) {
            CHECK(f.id == 77);
            if (f.message == CardMessage::Data) {
                CHECK((uint32_t)(f.payload[0] | f.payload[1] << 8 | f.payload[2] << 16) == from + bytes.size());
                bytes.append(reinterpret_cast<const char*>(f.payload) + 4, f.size - 4);
            } else REQUIRE(decode(f.payload, f.size, d));
        }
        return d;
    }
    std::map<std::string, uint32_t> list(const std::string& folder = "")
    {
        uint8_t p[kCardPayload];
        ask(CardMessage::List, 5, p, encodePath(p, folder));
        std::map<std::string, uint32_t> all;
        CardDone d;
        for (const CardFrame& f : got) {
            if (f.message == CardMessage::Done) { REQUIRE(decode(f.payload, f.size, d)); continue; }
            std::string in;
            CardEntry e;
            size_t at = 0;
            while (decodeEntry(f.payload, f.size, at, e)) {
                if (e.folder) in = e.name;
                else all[in + "/" + e.name] = e.size;
            }
            CHECK(at == f.size);
        }
        CHECK(d.size == all.size());
        CHECK(d.status == CardStatus::Ok);
        return all;
    }
};

uint32_t crc(const std::string& s) { return crosspad::crc32(0, reinterpret_cast<const uint8_t*>(s.data()), s.size()); }

} // namespace

TEST_CASE("card: what is mirrored", "[live]")
{
    for (const char* p : {"/crosspad", "/SONGS", "/crosspad/kits/Żółty kit/kit.json", "/SONGS/.elements/a/song.json", "/SONGS/a/clips/x.wav",
                          "/SONGS/a/.peaks/x.pk"})
        CHECK(cardMirrored(p));
    for (const char* p : {"", "/", "crosspad/x", "/other/x", "/crosspad/../x", "/crosspad//x", "/crosspad/x/", "/crosspad/./x", "/crosspad/firmware/a",
                          "/crosspad/screen.bmp", "/SONGS/a/.freeze/x.wav", "/SONGS/.bake/x.wav", "/SONGS/a/Backup/song.json", "/SONGS/a/song.json.tmp",
                          "/crosspad/a\\b", "/crosspad/C:x", "/crosspad/a\nb", "/crosspad/\xFF", "/crosspad/x. ", "/crosspad/x.",
                          "/crosspad/Firmware/a", "/crosspad/SCREEN.BMP", "/SONGS/a/BACKUP/x", "/SONGS/a/.Freeze/x", "/SONGS/a/x.TMP"})
        CHECK_FALSE(cardMirrored(p));
    CHECK_FALSE(cardMirrored("/crosspad/" + std::string(kCardPath, 'a')));
}

TEST_CASE("card: a file's name in a list is as strict as a path", "[live]")
{
    for (const char* name : {"kit.json", "Żółty.wav", "..x"}) {
        uint8_t p[kCardPayload];
        size_t n = 0, at = 0;
        CardEntry e;
        REQUIRE(encodeEntry(p, n, sizeof p, {false, name, 1, 2}));
        CHECK(decodeEntry(p, n, at, e));
    }
    for (const char* name : {"", ".", "..", "..\\..\\x", "C:x", "a/b", "/etc/x", "a\nb", "x.", "x ", "x.part", "\xFF"}) {
        uint8_t p[kCardPayload];
        size_t n = 0, at = 0;
        CardEntry e;
        REQUIRE(encodeEntry(p, n, sizeof p, {false, name, 1, 2}));
        CHECK_FALSE(decodeEntry(p, n, at, e));
    }
}

TEST_CASE("card: every mirrored file is listed, a folder too long for a frame included", "[live]")
{
    Card c;
    std::map<std::string, uint32_t> want;
    for (int k = 0; k < 40; ++k)
        for (int f = 0; f < 20; ++f) {
            const std::string p = "/crosspad/kits/a kit number " + std::to_string(k) + "/sample " + std::to_string(f) + ".wav";
            want[p] = (uint32_t)c.put(p, std::string((size_t)(k * f), 'x')).size();
        }
    want["/SONGS/Żółw/song.json"] = (uint32_t)c.put("/SONGS/Żółw/song.json", "{}").size();
    c.put("/SONGS/Żółw/.freeze/f.wav", "no");
    c.put("/elsewhere.txt", "no");
    Wire w(c);
    CHECK(w.list() == want);
    CHECK(w.list("/crosspad/kits/a kit number 3").size() == 20);
    CHECK(w.list("/SONGS/not there").empty());
}

TEST_CASE("card: a file comes whole, in parts, and with its CRC", "[live]")
{
    Card c;
    std::mt19937 rnd(1);
    std::string big;
    for (int i = 0; i < 100000; ++i) big += (char)rnd();
    c.put("/SONGS/a/clips/x.wav", big);
    Wire w(c);
    std::string got;
    CardDone d = w.get("/SONGS/a/clips/x.wav", 0, 0xFFFFFFFF, got);
    CHECK(d.status == CardStatus::Ok);
    CHECK((got == big));
    CHECK(d.size == big.size());
    CHECK(d.crc == crc(big));
    CHECK(d.modified > 1700000000u);

    std::string part;
    d = w.get("/SONGS/a/clips/x.wav", 65536, 1000, part);
    CHECK((part == big.substr(65536, 1000)));
    CHECK(d.crc == crc(part));
    part.clear();
    d = w.get("/SONGS/a/clips/x.wav", 200000, 1000, part);
    CHECK(d.status == CardStatus::Ok);
    CHECK(part.empty());

    uint8_t p[kCardPayload];
    w.ask(CardMessage::Check, 9, p, encodePath(p, "/SONGS/a/clips/x.wav"));
    REQUIRE(w.got.size() == 1);
    REQUIRE(decode(w.got[0].payload, w.got[0].size, d));
    CHECK(d.crc == crc(big));

    CHECK(w.get("/SONGS/a/none", 0, 10, part).status == CardStatus::Missing);
    CHECK(w.get("/SONGS/a", 0, 10, part).status == CardStatus::Missing);
    CHECK(w.get("/SONGS/../../etc/passwd", 0, 10, part).status == CardStatus::Refused);
}

TEST_CASE("card: what is written is told of, once, and before the bytes of a file", "[live]")
{
    Card c;
    c.put("/SONGS/a/x.wav", std::string(50000, 'x'));
    Wire w(c);
    w.server.written(c.at("/crosspad/kits/n/kit.json").c_str(), 10);
    w.server.written(c.at("/crosspad/kits/n/kit.json").c_str(), 20);
    w.server.written(c.at("/crosspad/kits/n/kit.json.tmp").c_str(), 20);
    w.server.removed(c.at("/SONGS/b").c_str());
    std::string got;
    uint8_t p[kCardPayload];
    w.ask(CardMessage::Get, 1, p, encodeGet(p, 0, 50000, "/SONGS/a/x.wav"));
    REQUIRE(w.got.size() > 3);
    CardChange change;
    uint32_t size;
    std::string path;
    REQUIRE(w.got[0].message == CardMessage::Changed);
    REQUIRE(decodeChange(w.got[0].payload, w.got[0].size, change, size, path));
    CHECK(change == CardChange::Written);
    CHECK(size == 20);
    CHECK(path == "/crosspad/kits/n/kit.json");
    REQUIRE(decodeChange(w.got[1].payload, w.got[1].size, change, size, path));
    CHECK(change == CardChange::Removed);
    CHECK(w.got[2].message == CardMessage::Data);

    // Written, gone with its folder, and written again: the last word is the last.
    w.got.clear();
    w.server.written(c.at("/SONGS/b/song.json").c_str(), 1);
    w.server.removed(c.at("/SONGS/b").c_str());
    w.server.written(c.at("/SONGS/b/song.json").c_str(), 2);
    w.pump();
    REQUIRE(w.got.size() == 3);
    REQUIRE(decodeChange(w.got[2].payload, w.got[2].size, change, size, path));
    CHECK((change == CardChange::Written && size == 2));

    for (int i = 0; i < 100; ++i) w.server.written(c.at("/SONGS/a/" + std::to_string(i)).c_str(), 1);
    w.got.clear();
    w.pump();
    REQUIRE(decodeChange(w.got[0].payload, w.got[0].size, change, size, path));
    CHECK(change == CardChange::Lost);
}

TEST_CASE("card: a file asked for while the card is listed does not wait for its end", "[live]")
{
    Card c;
    for (int k = 0; k < 50; ++k) c.put("/crosspad/kits/k" + std::to_string(k) + "/kit.json", "{}");
    Wire w(c);
    uint8_t p[kCardPayload], b[kCardFrame];
    w.server.onFrame(b, cardFrame(b, CardMessage::List, 1, p, 0));
    w.server.onFrame(b, cardFrame(b, CardMessage::Get, 2, p, encodeGet(p, 0, 100, "/crosspad/kits/k7/kit.json")));
    w.run();
    size_t get = 0, list = 0;
    for (size_t i = 0; i < w.got.size(); ++i) if (w.got[i].message == CardMessage::Done) (w.got[i].id == 2 ? get : list) = i;
    CHECK(get < list);
    CHECK(list == w.got.size() - 1);
}

TEST_CASE("card: nothing is kept once no computer follows", "[live]")
{
    Card c;
    c.put("/SONGS/a/x.wav", std::string(200000, 'x'));
    Wire w(c);
    uint8_t p[kCardPayload], b[kCardFrame];
    w.server.onFrame(b, cardFrame(b, CardMessage::Get, 1, p, encodeGet(p, 0, 200000, "/SONGS/a/x.wav")));
    w.server.stop();
    CHECK_FALSE(w.server.work());
    CHECK(w.server.next(b) == 0);
    w.server.written(c.at("/SONGS/a/x.wav").c_str(), 1);
    REQUIRE(w.server.start());                   // and again
    CHECK(w.list().size() == 1);
}

TEST_CASE("card: a computer that left in the middle of a file does not hold the worker", "[live]")
{
    Card c;
    c.put("/SONGS/a/x.wav", std::string(200000, 'x'));
    c.put("/SONGS/a/y.wav", std::string(200000, 'y'));
    /* Nobody takes a frame. The platform sees in the worker's wait that the computer left, as on
     * the board; the second time the next one is there before the worker looked again. */
    static CardServer* server;
    static int waits;
    static bool back;
    CardServer s(c.root.string().c_str(), [] {
        if (++waits == 3) { server->stop(); if (back) REQUIRE(server->start()); }
        REQUIRE(waits < 1000);
    });
    server = &s;
    uint8_t p[kCardPayload], b[kCardFrame];
    for (bool again : {false, true}) {
        waits = 0;
        back = again;
        REQUIRE(s.start());
        s.onFrame(b, cardFrame(b, CardMessage::Get, 1, p, encodeGet(p, 0, 200000, "/SONGS/a/x.wav")));
        s.onFrame(b, cardFrame(b, CardMessage::Check, 2, p, encodePath(p, "/SONGS/a/y.wav")));
        while (s.work()) {}                      // it comes back, though both blocks are full
        CHECK(waits == 3);
        CHECK(s.next(b) == 0);                   // and nothing of that file is for the next computer
    }
    CHECK(s.on());
    s.onFrame(b, cardFrame(b, CardMessage::Get, 1, p, encodeGet(p, 100, 50, "/SONGS/a/y.wav")));
    std::string bytes;
    CardDone d;
    d.status = CardStatus::Busy;
    for (int i = 0; i < 100 && d.status == CardStatus::Busy; ++i) {
        s.work();
        while (const size_t n = s.next(b)) {
            CardFrame f;
            REQUIRE(parseCard(b, n, f));
            if (f.message == CardMessage::Data) bytes.append(reinterpret_cast<const char*>(f.payload) + 4, f.size - 4);
            else REQUIRE(decode(f.payload, f.size, d));
        }
    }
    CHECK(d.status == CardStatus::Ok);
    CHECK(bytes == std::string(50, 'y'));
}

TEST_CASE("card: the CrossPad's Help comes with it", "[live]")
{
    Card c;
    c.put("/crosspad/a.txt", "abc");
    const std::string text = c.put("/elsewhere/instructions.md", std::string(5000, 'h'));
    Wire w(c, c.at("/elsewhere/instructions.md"));
    CHECK(w.list() == std::map<std::string, uint32_t>{{"/crosspad/a.txt", 3}, {kCardHelp, 5000}});
    CHECK(w.list("/crosspad").size() == 1);
    std::string got;
    CHECK(w.get(kCardHelp, 0, 9000, got).status == CardStatus::Ok);
    CHECK(got == text);
    Wire none(c, c.at("/elsewhere/gone.md"));
    CHECK(none.list().size() == 1);
    CHECK(none.get(kCardHelp, 0, 10, got).status == CardStatus::Missing);
}

TEST_CASE("card: a computer comes and goes while the worker works", "[live]")
{
    Card c;
    for (int k = 0; k < 30; ++k) c.put("/SONGS/s" + std::to_string(k) + "/song.json", std::string(3000, 'x'));
    CardServer server(c.root.string().c_str(), [] { std::this_thread::yield(); });
    std::atomic<bool> end{false};
    std::thread worker([&] { while (!end) if (!server.work()) std::this_thread::yield(); });
    std::thread port([&] { uint8_t b[kCardFrame]; while (!end) if (!server.next(b)) std::this_thread::yield(); });
    for (int i = 0; i < 3000; ++i) {
        uint8_t p[kCardPayload], b[kCardFrame];
        REQUIRE(server.start());
        server.onFrame(b, cardFrame(b, CardMessage::List, 1, p, 0));
        server.onFrame(b, cardFrame(b, CardMessage::Get, 2, p, encodeGet(p, 0, 9000, "/SONGS/s3/song.json")));
        server.written(c.at("/SONGS/s1/song.json").c_str(), 1);
        if (i % 3) std::this_thread::yield();
        server.stop();
        if (i % 2) std::this_thread::yield();
    }
    end = true;
    worker.join();
    port.join();
}

TEST_CASE("card: the first question of a computer that came back is answered", "[live]")
{
    Card c;
    c.put("/SONGS/a/x.wav", "0123456789");
    CardServer server(c.root.string().c_str(), [] { std::this_thread::yield(); });
    std::atomic<bool> end{false};
    std::thread worker([&] { while (!end) if (!server.work()) std::this_thread::yield(); });
    int lost = 0;
    for (unsigned id = 1; id <= 3000 && !lost; ++id) {
        uint8_t p[kCardPayload], b[kCardFrame];
        REQUIRE(server.start());
        server.onFrame(b, cardFrame(b, CardMessage::Get, id, p, encodeGet(p, 0, 10, "/SONGS/a/x.wav")));
        const auto late = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        for (bool answered = false; !answered && !lost;) {
            CardFrame f;
            if (const size_t n = server.next(b)) answered = parseCard(b, n, f) && f.id == id && f.message == CardMessage::Done;
            else if (std::chrono::steady_clock::now() > late) lost = (int)id;
            else std::this_thread::yield();
        }
        server.stop();
    }
    end = true;
    worker.join();
    CHECK(lost == 0);
}

TEST_CASE("card: rubbish is no question and no answer", "[live]")
{
    Card c;
    c.put("/SONGS/a/x.wav", "x");
    Wire w(c);
    std::mt19937 rnd(7);
    for (int i = 0; i < 20000; ++i) {
        uint8_t p[kCardPayload], b[kCardFrame];
        const size_t n = rnd() % kCardPayload;
        for (size_t k = 0; k < n; ++k) p[k] = (uint8_t)rnd();
        size_t len = cardFrame(b, (CardMessage)(rnd() % 32), rnd(), p, n);
        if (rnd() % 3 == 0) len = rnd() % (len + 1);
        if (rnd() % 3 == 0) b[rnd() % kCardFrame] = (uint8_t)rnd();
        w.server.onFrame(b, len);
        w.run();
        CardFrame f;
        if (!parseCard(b, len, f)) continue;
        CardEntry e; CardDone d; CardChange ch; uint32_t s; std::string path;
        for (size_t at = 0; decodeEntry(f.payload, f.size, at, e);) CHECK(at <= f.size);
        decode(f.payload, f.size, d);
        if (decodeChange(f.payload, f.size, ch, s, path) && ch != CardChange::Lost) CHECK(cardMirrored(path));
    }
}
