// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include "failing_card.hpp"
#include "fake_file_system.hpp"

#include "../src/util/JsonFile.hpp"

#include <filesystem>
#include <fstream>
#include <random>

namespace fs = std::filesystem;
using namespace crosspad;

namespace {

struct Dir {
    fs::path path = fs::temp_directory_path() / ("jsonfile_" + std::to_string(std::random_device{}()));
    Dir() { fs::create_directories(path); }
    ~Dir() { std::error_code ec; fs::remove_all(path, ec); }
};

std::string slurp(const std::string& p) {
    std::ifstream in(p);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void spit(const std::string& p, const char* text) { std::ofstream(p) << text; }

struct NoMemory final : ArduinoJson::Allocator {
    void* allocate(size_t) override { return nullptr; }
    void  deallocate(void*) override {}
    void* reallocate(void*, size_t) override { return nullptr; }
};

} // namespace

TEST_CASE("json file: whole or not at all", "[json][save]") {
    Dir d;
    const std::string path = (d.path / "x.json").string();
    JsonDocument doc;
    doc["v"] = 2;

    SECTION("the new one replaces the old, nothing left beside it") {
        spit(path, "old");
        REQUIRE(writeJsonFile(doc, path));
        CHECK(slurp(path) == "{\"v\":2}");
        CHECK_FALSE(fs::exists(path + ".tmp"));
        CHECK_FALSE(fs::exists(path + ".bak"));
    }
    SECTION("a document that ran out of memory is not written") {
        spit(path, "old");
        NoMemory none;
        JsonDocument starved(&none);
        starved["v"] = 2;
        REQUIRE(starved.overflowed());
        CHECK_FALSE(writeJsonFile(starved, path));
        CHECK(slurp(path) == "old");
    }
    SECTION("a full card") {
        spit(path, "old");
        for (int i = 0; i < 100; ++i) doc["list"][i] = i;
        bool ok = true;
        { test::FullCard full(64); ok = writeJsonFile(doc, path); }
        CHECK_FALSE(ok);
        CHECK(slurp(path) == "old");
        CHECK_FALSE(fs::exists(path + ".tmp"));
    }
    SECTION("the file cannot be asked about") {
        spit(path, "old");
        spit(path + ".bak", "older");
        test::FailingCard card;
        test::UseFileSystem use(card);
        card.failStat(path);
        CHECK_FALSE(writeJsonFile(doc, path));
        CHECK(slurp(path) == "old");
        CHECK(slurp(path + ".bak") == "older");
        CHECK_FALSE(fs::exists(path + ".tmp"));
    }
    SECTION("the .bak a cut save left is there until the new file is in") {
        spit(path + ".bak", "the only copy");
        const std::string missing = (d.path / "gone.tmp").string();
        CHECK_FALSE(swapInWritten(missing, path));
        CHECK(slurp(path + ".bak") == "the only copy");
        REQUIRE(writeJsonFile(doc, path));
        CHECK(slurp(path) == "{\"v\":2}");
        CHECK_FALSE(fs::exists(path + ".bak"));
    }
}

TEST_CASE("json file: the .tmp a cut left is the file until the next one is in", "[json][save]") {
    Dir d;
    const std::string path = (d.path / "x.json").string();
    JsonDocument doc;
    doc["v"] = 3;
    spit(path + ".bak", "{\"v\":1}");

    SECTION("whole: a save the card refuses leaves it as the file") {
        spit(path + ".tmp", "{\"v\":2}");
        doc["long"] = std::string(4000, 'x');
        test::FullCard full(1000);
        CHECK_FALSE(writeJsonFile(doc, path));
        CHECK(slurp(path) == "{\"v\":2}");
    }
    SECTION("whole: the next save replaces it") {
        spit(path + ".tmp", "{\"v\":2}");
        OwnFile own;
        uint64_t read = 0;
        REQUIRE(readOwn(path, own));
        REQUIRE(writeJsonFile(doc, path, &own));
        CHECK(slurp(path) == "{\"v\":3}");
        CHECK_FALSE(fs::exists(path + ".tmp"));
        CHECK_FALSE(fs::exists(path + ".bak"));
        REQUIRE(fileMarkOf(path, read));
        CHECK(own.knows(read));
    }
    SECTION("cut short: the .bak is the file, and stays when the save fails") {
        spit(path + ".tmp", "{\"v\":");
        doc["long"] = std::string(4000, 'x');
        test::FullCard full(1000);
        CHECK_FALSE(writeJsonFile(doc, path));
        CHECK_FALSE(fs::exists(path));
        CHECK(slurp(path + ".bak") == "{\"v\":1}");
    }
}
