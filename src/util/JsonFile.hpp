// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "JsonStdio.hpp"
#include "crosspad/platform/IFileSystem.hpp"
#include "crosspad/platform/OwnFile.hpp"

#include <ArduinoJson.h>

#include <cstdio>
#include <string>

namespace crosspad {

/// @p tmp, whole and closed, in @p path's place. The old file steps aside as
/// .bak and goes only once the new one is in: rename() does not replace on
/// FatFs. With no @p path -- a save cut between its renames -- the .bak is the
/// file, and stays until then too. False leaves what was there, and no @p tmp --
/// unless the old file could not be put back: then the .tmp is the newest copy.
inline bool swapInWritten(const std::string& tmp, const std::string& path)
{
    const std::string bak = path + ".bak";
    const FsStat old = getFileSystem().stat(path.c_str(), nullptr);
    if (old == FsStat::Failed) { std::remove(tmp.c_str()); return false; }
    bool hadOld = false;
    if (old == FsStat::Found) {
        std::remove(bak.c_str());
        hadOld = std::rename(path.c_str(), bak.c_str()) == 0;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        if (!hadOld || std::rename(bak.c_str(), path.c_str()) == 0) std::remove(tmp.c_str());
        return false;
    }
    std::remove(bak.c_str());
    return true;
}

/// @p mark: what @p path holds (fileMark()). False when it could not be read.
inline bool fileMarkOf(const std::string& path, uint64_t& mark)
{
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t buf[256];
    mark = kFileMarkStart;
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) mark = fileMark(mark, buf, n);
    const bool read = std::ferror(f) == 0;
    std::fclose(f);
    return read;
}

enum class JsonThere : uint8_t { No, Whole, Cut, NotRead };

/// Whether @p path is JSON to its end or one cut short. Keeps none of it.
inline JsonThere jsonThere(const std::string& path)
{
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return getFileSystem().stat(path.c_str(), nullptr) == FsStat::Missing ? JsonThere::No : JsonThere::NotRead;
    JsonDocument none, doc;
    none.set(false);
    JsonFileReader in(f);
    const DeserializationError err = deserializeJson(doc, in, DeserializationOption::Filter(none));
    const bool failed = std::ferror(f) != 0 || err == DeserializationError::NoMemory;
    std::fclose(f);
    return failed ? JsonThere::NotRead : err ? JsonThere::Cut : JsonThere::Whole;
}

/// @p copy: the file a reader of @p path gets -- @p path, else what a save cut
/// between its renames left: a whole .tmp, or the .bak -- or "" when there is
/// none. False when the card did not say.
inline bool newestCopy(const std::string& path, std::string& copy)
{
    copy.clear();
    const FsStat there = getFileSystem().stat(path.c_str(), nullptr);
    if (there == FsStat::Found) copy = path;
    if (there != FsStat::Missing) return there == FsStat::Found;
    const JsonThere tmp = jsonThere(path + ".tmp");
    if (tmp == JsonThere::Whole) copy = path + ".tmp";
    if (tmp == JsonThere::Whole || tmp == JsonThere::NotRead) return tmp == JsonThere::Whole;
    const FsStat bak = getFileSystem().stat((path + ".bak").c_str(), nullptr);
    if (bak == FsStat::Found) copy = path + ".bak";
    return bak != FsStat::Failed;
}

/// @p own from the card, before @p path is read: what its newest copy holds, or
/// nothing where there is none. False when the card did not say.
inline bool readOwn(const std::string& path, OwnFile& own)
{
    own.clear();
    std::string copy;
    if (!newestCopy(path, copy)) return false;
    if (copy.empty()) return true;
    uint64_t mark = 0;
    if (!fileMarkOf(copy, mark)) return false;
    own.holds(mark);
    return true;
}

/// What @p write(JsonFileWriter&) writes as @p path, through .tmp and .bak: a full
/// card, a card pulled out or a reset costs this save, never the file already
/// there. With @p own, only over a file that is the writer's, and only where that
/// file is, once it was there: own->foreign() when the folder is somebody else's.
template <typename Write>
bool writeThrough(const std::string& path, OwnFile* own, Write write)
{
    if (own) own->setForeign(false);
    std::string copy;
    if (!newestCopy(path, copy)) return false;
    if (own && !copy.empty()) {
        uint64_t there = 0;
        if (!fileMarkOf(copy, there)) return false;
        if (!own->knows(there)) { own->setForeign(true); return false; }
        own->holds(there);
    } else if (own && own->wasThere()) {
        /* It does not go by itself: this is another card, whose song of the
         * name has no such file. */
        const std::string folder = path.substr(0, path.find_last_of('/'));
        own->setForeign(getFileSystem().stat(folder.c_str(), nullptr) == FsStat::Found);
        return false;
    }
    const std::string tmp = path + ".tmp";
    /* The newest copy is not written over: it is the file first. */
    if (copy == tmp && std::rename(tmp.c_str(), path.c_str()) != 0) return false;
    FILE* f = std::fopen(tmp.c_str(), "w");
    if (!f) return false;
    JsonFileWriter out{f};
    write(out);
    if (own) own->mayHold(out.mark);       // from here it can be there, whatever the card answers
    if (!closeWritten(f)) { std::remove(tmp.c_str()); return false; }
    if (!swapInWritten(tmp, path)) return false;
    if (own) own->holds(out.mark);
    return true;
}

/// @p doc as @p path (writeThrough()). A document that ran out of memory is
/// missing values without a word, and is not written.
inline bool writeJsonFile(const JsonDocument& doc, const std::string& path, OwnFile* own = nullptr)
{
    if (doc.overflowed()) return false;
    return writeThrough(path, own, [&](JsonFileWriter& out) { serializeJson(doc, out); });
}

} // namespace crosspad
