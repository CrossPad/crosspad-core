// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "JsonStdio.hpp"
#include "crosspad/platform/IFileSystem.hpp"

#include <ArduinoJson.h>

#include <cstdio>
#include <string>

namespace crosspad {

/// @p tmp, whole and closed, in @p path's place. The old file steps aside as
/// .bak and goes only once the new one is in: rename() does not replace on
/// FatFs. With no @p path -- a save cut between its renames -- the .bak is the
/// file, and stays until then too. False leaves what was there, and no @p tmp.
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
        if (hadOld) std::rename(bak.c_str(), path.c_str());
        std::remove(tmp.c_str());
        return false;
    }
    std::remove(bak.c_str());
    return true;
}

/// @p mark: what @p path holds (fileMark()), 0 when there is no such file.
/// False when the card did not say.
inline bool fileMarkOf(const std::string& path, uint64_t& mark)
{
    mark = 0;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return getFileSystem().stat(path.c_str(), nullptr) == FsStat::Missing;
    uint8_t buf[256];
    uint64_t m = kFileMarkStart;
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) m = fileMark(m, buf, n);
    const bool read = std::ferror(f) == 0;
    std::fclose(f);
    if (read) mark = m;
    return read;
}

/// @p path is JSON to its end, not one cut short. Keeps none of it.
inline bool wholeJson(const std::string& path)
{
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return false;
    JsonDocument none, doc;
    none.set(false);
    JsonFileReader in(f);
    const DeserializationError err = deserializeJson(doc, in, DeserializationOption::Filter(none));
    std::fclose(f);
    return !err;
}

/// @p doc as @p path, through .tmp and .bak: a full card, a card pulled out or a
/// reset costs this save, never the file already there. A document that ran out
/// of memory is missing values without a word, and is not written. @p mark, when
/// given, is what the file holds after it (fileMarkOf()).
inline bool writeJsonFile(const JsonDocument& doc, const std::string& path, uint64_t* mark = nullptr)
{
    if (doc.overflowed()) return false;
    const std::string tmp = path + ".tmp";
    /* A save cut between its renames left the newest copy as the .tmp: it is
     * the file, and this one must not be written over it. */
    if (getFileSystem().stat(path.c_str(), nullptr) == FsStat::Missing && wholeJson(tmp) &&
        std::rename(tmp.c_str(), path.c_str()) != 0) return false;
    FILE* f = std::fopen(tmp.c_str(), "w");
    if (!f) return false;
    JsonFileWriter out{f};
    serializeJson(doc, out);
    if (!closeWritten(f)) { std::remove(tmp.c_str()); return false; }
    if (!swapInWritten(tmp, path)) return false;
    if (mark) *mark = out.mark;
    return true;
}

} // namespace crosspad
