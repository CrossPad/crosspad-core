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

/// @p doc as @p path, through .tmp and .bak: a full card, a card pulled out or a
/// reset costs this save, never the file already there. A document that ran out
/// of memory is missing values without a word, and is not written.
inline bool writeJsonFile(const JsonDocument& doc, const std::string& path)
{
    if (doc.overflowed()) return false;
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "w");
    if (!f) return false;
    JsonFileWriter out{f};
    serializeJson(doc, out);
    if (!closeWritten(f)) { std::remove(tmp.c_str()); return false; }
    return swapInWritten(tmp, path);
}

} // namespace crosspad
