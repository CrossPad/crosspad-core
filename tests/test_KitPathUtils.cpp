// SPDX-License-Identifier: GPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include "crosspad/kit/KitPathUtils.hpp"

using namespace crosspad;

TEST_CASE("kit paths: a logical path gets the mount in front", "[kit]") {
    setKitPathFsPrefix("/sdcard");
    CHECK(kitFsPath("/crosspad/kits/BASIC/SAMPLES/1.wav") == "/sdcard/crosspad/kits/BASIC/SAMPLES/1.wav");
    CHECK(kitFsPath("").empty());
    setKitPathFsPrefix("");
    CHECK(kitFsPath("/crosspad/kits/BASIC/1.wav") == "/crosspad/kits/BASIC/1.wav");
}

TEST_CASE("kit paths: a sample with fx lives beside it, a file per setting", "[kit]") {
    const std::string s = "/crosspad/kits/BASIC/SAMPLES/1.wav";
    CHECK(renderedSamplePath(s, SampleFx{3, 0, 0}) == "/crosspad/kits/BASIC/SAMPLES/.fx/1_p+3.wav");
    CHECK(renderedSamplePath("/k/kick.WAV", SampleFx{-12, 200, 8000}) == "/k/.fx/kick_p-12_h200_l8000.wav");
    CHECK(renderedSamplePath(s, SampleFx{0, 0, 5000}) == "/crosspad/kits/BASIC/SAMPLES/.fx/1_l5000.wav");
    CHECK(renderedSamplePath(s, SampleFx{0, 0, 0, true}) == "/crosspad/kits/BASIC/SAMPLES/.fx/1_r.wav");
    CHECK(renderedSamplePath(s, SampleFx{-2, 0, 0, false, true}) == "/crosspad/kits/BASIC/SAMPLES/.fx/1_p-2k.wav");
    CHECK(renderedSamplePath(s, SampleFx{}) == s);
}

TEST_CASE("kit paths: a kit.json cannot name a sample outside the kit's folder", "[kit][untrusted]") {
    setKitPathFsPrefix("/nowhere");
    const auto at = [](const std::string& sample) { return resolveKitSamplePath("/crosspad/kits/A/kit.json", sample); };
    const std::string kit = "/crosspad/kits/A/";

    CHECK(at("../B/1.wav") == kit + "B/1.wav");
    CHECK(at("../../../../etc/1.wav") == kit + "etc/1.wav");
    CHECK(at("SAMPLES/../../1.wav") == kit + "1.wav");
    CHECK(at("SAMPLES/./..//../1.wav") == kit + "1.wav");
    CHECK(at("..\\..\\1.wav") == kit + "1.wav");             // a separator where the simulator runs on Windows
    CHECK(at("..") == kit);
    // Which of the two separates depends on the system that opens the path: a
    // name mixing them must not climb under either reading.
    CHECK(at("a\\b/../../1.wav") == kit + "1.wav");
    CHECK(at("a/b\\..\\..\\1.wav") == kit + "1.wav");
    CHECK(at("a\\b/../1.wav") == kit + "a/1.wav");
    CHECK(at("/a\\b/../../../1.wav") == "/1.wav");
    CHECK(at("SAMPLES/../own.wav") == kit + "own.wav");
    CHECK(at("/../../etc/1.wav") == "/etc/1.wav");           // from the card's root: not above the card

    // What a pad with fx would write goes the same way.
    CHECK(renderedSamplePath(at("../../1.wav"), SampleFx{3, 0, 0}) == kit + ".fx/1_p+3.wav");
    setKitPathFsPrefix("");
}

TEST_CASE("kit paths: dots in a name are a name", "[kit][untrusted]") {
    setKitPathFsPrefix("/nowhere");
    const std::string kit = "/crosspad/kits/A/";
    for (const char* sample : {"kick..wav", "..kick.wav", "kick...wav", "a..b/1.wav", "..a/1.wav", "a../1.wav", ".../1.wav",
                               "./1.wav", "a//1.wav", "a\\b.wav", "a\\b/1.wav", "a\\..b.wav"}) {
        INFO(sample);
        CHECK(resolveKitSamplePath(kit + "kit.json", sample) == kit + sample);
    }
    CHECK(resolveKitSamplePath(kit + "kit.json", "/crosspad/samples/a..b.wav") == "/crosspad/samples/a..b.wav");
    setKitPathFsPrefix("");
}
