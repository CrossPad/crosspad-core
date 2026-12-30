// SPDX-License-Identifier: GPL-3.0-or-later
//
// The kit list's room: every kit on the card listed with kSpareKits to spare,
// kits made while the board runs added into it, and a removed kit's slot
// taken once the spare is gone.
#include <catch2/catch_test_macros.hpp>
#include "crosspad/kit/KitFolders.hpp"
#include "crosspad/kit/PortableKitLoader.hpp"
#include "crosspad/live/ReadOnly.hpp"
#include "crosspad/live/StateFeed.hpp"
#include "crosspad/platform/PlatformServices.hpp"
#include "crosspad/util/HeapRoom.hpp"

#include <filesystem>
#include <fstream>
#include <string>

using crosspad::KitFolders;
using crosspad::PortableKitLoader;
namespace fs = std::filesystem;

namespace {

constexpr const char* kKits = "/crosspad/kits";

/// A card root of its own, with kit folders written under crosspad/kits.
struct Card {
    explicit Card(const char* name) : root(name)
    {
        fs::remove_all(root);
        fs::create_directories(root + kKits);
    }
    ~Card() { fs::remove_all(root); }

    /// One kit folder with its kit.json, in @p folder; the logical path addKit() takes.
    std::string kit(const std::string& name, const char* folder = kKits) const
    {
        const std::string dir = root + folder + "/" + name;
        fs::create_directories(dir);
        std::ofstream(dir + "/kit.json") << "{\"name\":\"" << name << "\",\"pads\":[]}";
        return std::string(folder) + "/" + name + "/kit.json";
    }

    std::string root;
};

} // namespace

TEST_CASE("scanKits lists every kit and leaves kSpareKits of room", "[kit]")
{
    Card card("kitroom_scan");
    constexpr int kOnCard = 40;   // past the old first guess of 32, which the list doubled out of
    for (int i = 0; i < kOnCard; ++i) card.kit("K" + std::to_string(i));
    PortableKitLoader loader(card.root);
    loader.scanKits(kKits);
    REQUIRE(loader.getKitCount() == kOnCard);

    for (size_t i = 0; i < PortableKitLoader::kSpareKits; ++i) {
        const int id = loader.addKit(card.kit("NEW" + std::to_string(i)));
        CHECK(id == kOnCard + static_cast<int>(i));
    }
    CHECK(loader.getKitCount() == kOnCard + static_cast<int>(PortableKitLoader::kSpareKits));
}

TEST_CASE("addKit takes a removed kit's slot once the spare is used up", "[kit]")
{
    Card card("kitroom_reuse");
    for (int i = 0; i < 3; ++i) card.kit("K" + std::to_string(i));
    PortableKitLoader loader(card.root);
    loader.scanKits(kKits);
    REQUIRE(loader.getKitCount() == 3);
    for (size_t i = 0; i < PortableKitLoader::kSpareKits; ++i) {
        REQUIRE(loader.addKit(card.kit("NEW" + std::to_string(i))) >= 0);
    }

    const std::string late = card.kit("LATE");
    CHECK(loader.addKit(late) == -1);   // full, and nothing removed yet

    REQUIRE(loader.removeKit(1));
    CHECK(loader.getKit(1)->path.empty());
    CHECK(loader.addKit(late) == 1);
    CHECK(loader.getKit(1)->name == "LATE");
    CHECK(loader.findKitIdByPath(late) == 1);
}

TEST_CASE("scanKitFolders lists the kits of every folder, and a missing one has none", "[kit]")
{
    Card card("kitroom_folders");
    card.kit("PERF");
    const std::string drums = card.kit("808", KitFolders::kDrums);
    const std::string slice = card.kit("Chops", KitFolders::kSlicer);
    PortableKitLoader loader(card.root);
    loader.scanKitFolders({KitFolders::kKits, KitFolders::kDrums, KitFolders::kSlicer, "/crosspad/none"});
    REQUIRE(loader.getKitCount() == 3);
    CHECK(loader.findKitIdByPath(drums) >= 0);
    CHECK(loader.findKitIdByPath(slice) >= 0);
    CHECK(KitFolders::in(drums, KitFolders::kDrums));
    CHECK_FALSE(KitFolders::in(drums, KitFolders::kKits));
    CHECK_FALSE(KitFolders::in("/crosspad/drumsX/a/kit.json", KitFolders::kDrums));
}

TEST_CASE("a kit's unsaved edits are written for a computer, and it stays unsaved", "[kit][live]")
{
    Card card("kitroom_draft");
    const std::string path = card.kit("A");
    PortableKitLoader loader(card.root);
    loader.scanKits(kKits);
    auto& services = crosspad::getPlatformServices();
    auto* const before = services.kitManager;
    services.kitManager = &loader;

    CHECK_FALSE(crosspad::live::writeDraft());               // no kit
    REQUIRE(loader.loadKit(*loader.getKit(0)).success);
    CHECK_FALSE(crosspad::live::writeDraft());               // nothing unsaved
    crosspad::KitInfo& kit = *loader.getCurrentKit();
    kit.name = "edited";
    kit.pads[3].dirtyModified = true;
    CHECK(crosspad::live::readKit(false, 0).edited);
    CHECK(crosspad::live::writeDraft());
    services.kitManager = before;

    crosspad::KitInfo saved, draft;
    REQUIRE(loader.readKitCopy(path, saved));
    CHECK(saved.name == "A");
    REQUIRE(loader.readKitCopy(crosspad::live::kDraft, draft));
    CHECK(draft.name == "edited");
    CHECK(kit.path == path);
    CHECK(kit.pads[3].dirtyModified);
    loader.scanKits(kKits);
    CHECK(loader.getKitCount() == 1);

    /* On a card that is only read a kit is edited in memory; a copy for oneself is no save. */
    crosspad::live::setCardReadOnly(true);
    CHECK(loader.saveKit(draft));
    CHECK(loader.writeKitCopy(draft, "/copy.json"));
    crosspad::live::setCardReadOnly(false);
    CHECK(fs::exists(card.root + "/copy.json"));
    REQUIRE(loader.readKitCopy(crosspad::live::kDraft, draft));
    CHECK(draft.name == "edited");
}

namespace {
std::size_t gLargestBlock = 0;   // the biggest block the scan is told the heap has
struct SmallHeap {
    explicit SmallHeap(std::size_t largest)
    {
        gLargestBlock = largest;
        crosspad::heapRoomForTest() = [](std::size_t bytes) { return bytes <= gLargestBlock; };
    }
    ~SmallHeap() { crosspad::heapRoomForTest() = nullptr; }
};
} // namespace

TEST_CASE("a kit scan short of memory lists the kits there is room for", "[kit]")
{
    Card card("kitroom_small_heap");
    constexpr int kOnCard = 10;
    for (int i = 0; i < kOnCard; ++i) card.kit("K" + std::to_string(i));
    PortableKitLoader loader(card.root);
    {
        // No room for the spare ones: every kit is still there.
        SmallHeap heap(kOnCard * sizeof(crosspad::KitInfo));
        loader.scanKits(kKits);
        CHECK(loader.getKitCount() == kOnCard);
    }
    {
        // Ten do not fit, five do.
        SmallHeap heap(6 * sizeof(crosspad::KitInfo));
        loader.scanKits(kKits);
        CHECK(loader.getKitCount() == kOnCard / 2);
    }
    {
        SmallHeap heap(64);   // not even the folder's names
        loader.scanKits(kKits);
        CHECK(loader.getKitCount() == 0);
    }
    loader.scanKits(kKits);   // the next scan, with memory again
    CHECK(loader.getKitCount() == kOnCard);
}

TEST_CASE("a kit.json with more text than there is memory is left out, the others are listed", "[kit]")
{
    Card card("kitroom_long_text");
    card.kit("A");
    card.kit("B");
    const std::string big = card.kit("BIG");
    std::ofstream(card.root + big) << "{\"name\":\"BIG\",\"description\":\"" << std::string(60000, 'x')
                                   << "\",\"pads\":[]}";
    PortableKitLoader loader(card.root);
    {
        SmallHeap heap(100000);
        loader.scanKits(kKits);
        CHECK(loader.getKitCount() == 2);
        CHECK(loader.findKitIdByPath(big) == -1);
        CHECK(loader.addKit(big) == -1);
    }
    loader.scanKits(kKits);
    CHECK(loader.getKitCount() == 3);
}

TEST_CASE("a kit scan asks for memory before every folder name it keeps", "[kit]")
{
    Card card("kitroom_folder_names");
    constexpr int kFolders = 40;   // without a kit: names are all there is to keep
    for (int i = 0; i < kFolders; ++i)
        std::filesystem::create_directories(card.root + kKits + "/" + std::string(100, 'n') + std::to_string(i));
    static int asked;
    asked = 0;
    crosspad::heapRoomForTest() = [](std::size_t) { ++asked; return true; };
    PortableKitLoader loader(card.root);
    loader.scanKits(kKits);
    crosspad::heapRoomForTest() = nullptr;
    // Once for the name (a long one is a block of its own), once on the way into the folder.
    CHECK(asked >= 2 * kFolders);
}

TEST_CASE("heapHasRoom asks the heap", "[heap]")
{
    CHECK(crosspad::heapHasRoom(0));
    CHECK(crosspad::heapHasRoom(64 * 1024));
    CHECK_FALSE(crosspad::heapHasRoom(static_cast<std::size_t>(-1) / 4));
}
