// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/**
 * @file CardWire.hpp
 * @brief The card of a CrossPad, read by the computer that shows it: the frames.
 *
 *   F0 7D 1F 0E <message> <id: 2 x 7 bit> <packed> F7
 *
 * The computer asks, with an id of its own; the CrossPad answers with the same
 * id, and tells of every file written meanwhile (Changed) by itself. Nothing
 * here writes to the card: there is no message for it. `packed` is as in the
 * state frames (LiveState.hpp), numbers are little endian. Paths start at the
 * card's root with a '/', are UTF-8 and lie in the mirrored folders.
 */

#include <cstddef>
#include <cstdint>
#include <string>

namespace crosspad::live {

constexpr uint8_t kCardSub = 0x0E;
constexpr size_t  kCardHead = 7;                 ///< F0 .. the id
constexpr size_t  kCardPayload = 210;            ///< of a frame, unpacked
constexpr size_t  kCardFrame = kCardHead + kCardPayload / 7 * 8 + 1;
constexpr size_t  kCardPath = 190;               ///< bytes; a longer path is not mirrored
/// Not of the card: the CrossPad's own Help, one text a firmware kit, given under this name.
constexpr char    kCardHelp[] = "/crosspad/help.md";
constexpr unsigned kCardIds = 1u << 14;

enum class CardMessage : uint8_t {
    /* the computer */
    List = 1,          ///< the mirrored files, all or of one folder: Entries ..., Done
    Get,               ///< a part of a file: Data ..., Done
    Check,             ///< a whole file's size and CRC: Done
    /* the CrossPad */
    Entries = 0x11,
    Data,
    Done,
    Changed,           ///< id 0
};

enum class CardStatus : uint8_t { Ok = 0, Missing, Refused, Failed, Busy };
enum class CardChange : uint8_t {
    Written = 0,
    Removed,           ///< a file, or a folder and all in it
    Folder,            ///< a folder renamed to this: list it
    Lost,              ///< too many to tell: list the card
};

/// A part of a file: its CRC-32 (util/Crc32.hpp) is of the bytes sent, the size and the time of the file.
struct CardDone {
    CardStatus status = CardStatus::Ok;
    uint32_t   size = 0;                         ///< of the file; List: how many files
    uint32_t   modified = 0;                     ///< unix seconds
    uint32_t   crc = 0;
};

struct CardFrame {
    CardMessage message;
    unsigned    id;
    uint8_t     payload[kCardPayload];
    size_t      size;
};
size_t cardFrame(uint8_t* out, CardMessage m, unsigned id, const uint8_t* payload, size_t n);
bool   parseCard(const uint8_t* d, size_t n, CardFrame& out);

/// Whether a file or folder by this path is on both sides. Not: firmware packages, backups,
/// renders each side makes for itself, a file only half written, a path up and out.
bool cardMirrored(const std::string& path);

/* Payloads. Each decode is false for bytes that are not one. */
size_t encodeGet(uint8_t* out, uint32_t offset, uint32_t length, const std::string& path);
bool   decodeGet(const uint8_t* d, size_t n, uint32_t& offset, uint32_t& length, std::string& path);
size_t encodePath(uint8_t* out, const std::string& path);
bool   decodePath(const uint8_t* d, size_t n, std::string& path);
size_t encode(uint8_t* out, const CardDone& done);
bool   decode(const uint8_t* d, size_t n, CardDone& out);
size_t encodeChange(uint8_t* out, CardChange change, uint32_t size, const std::string& path);
bool   decodeChange(const uint8_t* d, size_t n, CardChange& change, uint32_t& size, std::string& path);

/// Entries: a folder's path, then its files; a folder may go on in the next frame.
struct CardEntry {
    bool        folder = false;
    std::string name;                            ///< a folder's path, or a file's name
    uint32_t    size = 0, modified = 0;
};
/// Appended to @p out at @p at; false, and nothing written, when it does not fit in @p max.
bool encodeEntry(uint8_t* out, size_t& at, size_t max, const CardEntry& e);
/// The entry at @p at, which moves behind it; false at the end or at rubbish.
bool decodeEntry(const uint8_t* d, size_t n, size_t& at, CardEntry& e);

} // namespace crosspad::live
