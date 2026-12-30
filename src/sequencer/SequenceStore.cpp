// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/sequencer/SequenceStore.hpp"
#include "crosspad/platform/IFileSystem.hpp"
#include "../util/JsonFile.hpp"

#include <ArduinoJson.h>

#include <cstdio>
#include <new>

namespace crosspad {

namespace {

/* The caller is expected not to save while recording; a hit landing during
 * the build below can still reach the file as a stale velocity, which the
 * next save corrects. That is deliberate: locking the pattern for the
 * length of a card write would stall the beat, and a wrong velocity in one
 * event is a far smaller price. */
void build(JsonDocument& doc, const PatternSequencer& seq)
{
    doc["version"] = SequenceStore::kVersion;
    doc["ppq"]     = (int)PatternSequencer::kPpq;
    doc["bpm"]     = seq.getClickBpm();
    doc["active"]  = seq.activeScene();

    /* As many scenes as the kit has, not as many as the engine could hold: the
     * file is what says how many a kit came with. */
    JsonArray scenes = doc["scenes"].to<JsonArray>();
    for (uint8_t s = 0; s < seq.sceneCount(); ++s) {
        JsonObject o = scenes.add<JsonObject>();
        o["bars"] = seq.sceneBars(s);
        /* Its swing, only where it has one: a file from before reads straight. */
        if (seq.sceneSwing(s)) {
            o["swing"] = seq.sceneSwing(s);
            o["swing_per_beat"] = seq.sceneSwingPerBeat(s);
            /* The pads it moves, only when not all of them: firmware from
             * before swings every pad, which is what most scenes say. */
            if (seq.sceneSwingPads(s) != 0xFFFF) o["swing_pads"] = seq.sceneSwingPads(s);
        }
        JsonArray evs = o["events"].to<JsonArray>();
        for (uint16_t i = 0; i < seq.eventCount(s); ++i) {
            uint32_t ticks = 0; uint8_t pad = 0, vel = 0;
            if (!seq.eventAtTicks(s, i, ticks, pad, vel)) continue;
            /* A triple rather than named fields: a full scene is 192 of these
             * and the card is slow enough that the shape matters. */
            JsonArray e = evs.add<JsonArray>();
            e.add(ticks);
            e.add(pad);
            e.add(vel);
            /* The length only where there is one: a hit stays a triple, and
             * firmware from before lengths reads the first three and plays it
             * as a hit. What the hit sounded as (PadPerformance, one byte) only
             * where it was not plain, after the length -- 0 there for a hit --
             * so firmware from before it reads what it knows and skips it. */
            const uint32_t len = seq.eventLengthTicks(s, i);
            const uint8_t perf = seq.eventPerformance(s, i).pack();
            if (len || perf) e.add(len);
            if (perf) e.add(perf);
        }
    }

    /* The arrangement: blocks as [scene, repeats] pairs, in playing order. */
    JsonObject song = doc["song"].to<JsonObject>();
    song["loop"] = seq.songLoop();
    JsonArray blocks = song["blocks"].to<JsonArray>();
    for (uint8_t b = 0; b < seq.songLength(); ++b) {
        uint8_t scene = 0, reps = 0;
        if (!seq.songBlock(b, scene, reps)) continue;
        JsonArray pair = blocks.add<JsonArray>();
        pair.add(scene);
        pair.add(reps);
    }
}

void apply(PatternSequencer& seq, const JsonDocument& doc);

} // namespace

bool SequenceStore::save(const PatternSequencer& seq, const std::string& path, OwnFile* own)
{
    /* Written beside the real file and renamed over it. A card pulled or a board
     * reset halfway through then costs the *new* take, never the one already
     * on the card -- an SD write is not atomic and this file is the only copy
     * of every groove on the board. */
    JsonDocument doc;
    build(doc, seq);
    return writeJsonFile(doc, path, own);
}

struct PackedScenes { JsonDocument doc; };

std::shared_ptr<const PackedScenes> SequenceStore::pack(const PatternSequencer& seq)
{
    std::shared_ptr<PackedScenes> out(new (std::nothrow) PackedScenes);
    if (!out) return out;
    build(out->doc, seq);
    if (out->doc.overflowed()) return nullptr;
    out->doc.shrinkToFit();
    return out;
}

bool SequenceStore::savePacked(const PackedScenes& scenes, const std::string& path, OwnFile* own)
{
    return writeJsonFile(scenes.doc, path, own);
}

void SequenceStore::openPacked(PatternSequencer& seq, const PackedScenes& scenes) { apply(seq, scenes.doc); }

bool SequenceStore::load(PatternSequencer& seq, const std::string& path)
{
    return open(seq, path) == SequenceLoad::Loaded;
}

SequenceLoad SequenceStore::open(PatternSequencer& seq, const std::string& path)
{
    JsonDocument doc;
    bool any = false;
    bool found = false;
    for (const char* suffix : {"", ".tmp", ".bak"}) {
        const std::string p = path + suffix;
        FILE* file = std::fopen(p.c_str(), "r");
        if (!file) {
            /* Only "no such file" is absent. A file that will not open -- on
             * the board, every FAT handle taken at boot -- is still somebody's
             * grooves, and must not read as "no scenes". */
            if (getFileSystem().stat(p.c_str(), nullptr) == FsStat::Missing) continue;
            /* What a cut save left beside it is older or half of it: not shown
             * for it, to be saved over it. */
            return SequenceLoad::Unreadable;
        }
        any = true;
        doc.clear();
        JsonFileReader in(file);
        const DeserializationError err = deserializeJson(doc, in);
        std::fclose(file);
        if (err == DeserializationError::NoMemory) return SequenceLoad::Unreadable;
        if (err) continue;
        if (doc["version"].as<int>() > kVersion) return SequenceLoad::Unreadable;
        found = true;
        break;
    }
    if (!found) return any ? SequenceLoad::Unreadable : SequenceLoad::Absent;
    apply(seq, doc);
    return SequenceLoad::Loaded;
}

namespace {

void apply(PatternSequencer& seq, const JsonDocument& doc)
{
    /* Tempo first: every tick-to-sample conversion below reads it, and so does
     * the trim inside setSceneBars. */
    const float bpm = doc["bpm"] | 0.0f;
    if (bpm > 0.0f) seq.setClickBpm(bpm);

    const int ppq = doc["ppq"] | (int)PatternSequencer::kPpq;

    /* Only now, with a file that parsed: whatever the sequencer held stays
     * if the file cannot be read. */
    seq.resetScenes();

    JsonArrayConst scenes = doc["scenes"].as<JsonArrayConst>();
    /* The count first: setSceneBars() and addEventTicks() both refuse a scene
     * the kit does not have. A file from before scenes were countable holds
     * four, which is exactly what it will say here. */
    size_t sceneN = scenes.size();
    if (sceneN == 0) sceneN = 1;
    if (sceneN > PatternSequencer::kNumSequences) sceneN = PatternSequencer::kNumSequences;
    seq.setSceneCount((uint8_t)sceneN);

    uint8_t s = 0;
    for (JsonObjectConst o : scenes) {
        if (s >= seq.sceneCount()) break;
        /* Bars before events: an event is refused if it falls past the scene's
         * end, and the end is not known until the length is. */
        const uint8_t bars = o["bars"] | 4;
        seq.setSceneBars(s, bars);
        seq.setSceneSwing(s, o["swing"] | 0, o["swing_per_beat"] | 2);
        seq.setSceneSwingPads(s, o["swing_pads"] | 0xFFFF);

        for (JsonArrayConst e : o["events"].as<JsonArrayConst>()) {
            if (e.size() < 3) continue;
            uint32_t ticks = e[0].as<uint32_t>();
            uint32_t len = e.size() > 3 ? e[3].as<uint32_t>() : 0;
            /* A file written with a different resolution still lands on the
             * right beat; only its sub-tick detail is lost. */
            if (ppq > 0 && ppq != (int)PatternSequencer::kPpq) {
                ticks = (uint32_t)(((uint64_t)ticks * PatternSequencer::kPpq) / (uint32_t)ppq);
                len = (uint32_t)(((uint64_t)len * PatternSequencer::kPpq) / (uint32_t)ppq);
            }
            const crosspad::PadPerformance perf =
                crosspad::PadPerformance::unpack(e.size() > 4 ? e[4].as<uint8_t>() : 0);
            seq.addEventTicks(s, ticks, e[1].as<uint8_t>(), e[2].as<uint8_t>(), len, perf);
        }
        ++s;
    }

    /* After the scenes: a block naming a scene the file does not have is
     * refused, and the count is only known now. A file from before songs
     * has none, which is an empty arrangement. */
    JsonObjectConst song = doc["song"].as<JsonObjectConst>();
    while (seq.songLength()) seq.songRemove(0);
    seq.setSongLoop(song["loop"] | true);
    for (JsonArrayConst pair : song["blocks"].as<JsonArrayConst>()) {
        if (pair.size() < 2) continue;
        seq.songInsert(seq.songLength(), pair[0].as<uint8_t>(), pair[1].as<uint8_t>());
    }

    seq.selectScene(doc["active"] | 0);
    /* Freshly loaded is exactly what the card holds. */
    seq.clearDirty();
}

} // namespace

} // namespace crosspad
