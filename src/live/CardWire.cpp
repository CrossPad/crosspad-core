// SPDX-License-Identifier: GPL-3.0-or-later
#include "crosspad/live/CardWire.hpp"
#include "Wire.hpp"

#include <algorithm>
#include <cstring>

namespace crosspad::live {
namespace {

void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i)); }
uint32_t get32(const uint8_t* p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/// A name of the card's, whatever bytes: control characters, '\' and broken UTF-8 make it unusable here.
bool usable(const std::string& s)
{
    for (size_t i = 0; i < s.size();) {
        const uint8_t c = (uint8_t)s[i];
        const size_t n = utf8Length(s, i);
        if (!n || c < 0x20 || c == 0x7F || std::strchr("\\:*?\"<>|", c)) return false;
        i += n;
    }
    return true;
}

/// The card's file system does not tell "Backup" from "BACKUP": neither do the names left out.
bool same(const char* a, const char* b, size_t n)
{
    auto low = [](char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; };
    for (size_t i = 0; i < n; ++i) if (low(a[i]) != low(b[i])) return false;
    return true;
}
bool is(const std::string& s, const char* name) { return s.size() == std::strlen(name) && same(s.data(), name, s.size()); }
bool ends(const std::string& s, const char* with)
{
    const size_t n = std::strlen(with);
    return s.size() >= n && same(s.data() + s.size() - n, with, n);
}

} // namespace

bool cardMirrored(const std::string& path)
{
    if (path.size() > kCardPath || path.empty() || path[0] != '/' || !usable(path)) return false;
    static const char* const kNot[] = {".", "..", "", "Backup", ".freeze", ".bake"};
    std::string first, second;
    for (size_t at = 1, i = 0; at <= path.size(); ++i) {
        const size_t e = std::min(path.find('/', at), path.size());
        const std::string part = path.substr(at, e - at);
        for (const char* n : kNot) if (is(part, n)) return false;
        if (part.back() == '.' || part.back() == ' ') return false;    // Windows would drop them
        if (i == 0) first = part;
        if (i == 1) second = part;
        at = e + 1;
    }
    if (first == "crosspad" ? is(second, "firmware") || is(second, "screen.bmp") : first != "SONGS") return false;
    return !ends(path, ".part") && !ends(path, ".tmp") && !ends(path, ".bak");
}

size_t cardFrame(uint8_t* out, CardMessage m, unsigned id, const uint8_t* payload, size_t n)
{
    if (n > kCardPayload) n = kCardPayload;
    const uint8_t head[] = {0xF0, 0x7D, 0x1F, kCardSub, (uint8_t)m};
    std::memcpy(out, head, sizeof head);
    put7(out + 5, id % kCardIds, 2);
    size_t at = kCardHead;
    at += pack7(out + at, payload, n);
    out[at++] = 0xF7;
    return at;
}

bool parseCard(const uint8_t* d, size_t n, CardFrame& out)
{
    if (n < kCardHead + 1 || n > kCardFrame || d[0] != 0xF0 || d[1] != 0x7D || d[2] != 0x1F || d[3] != kCardSub || d[n - 1] != 0xF7)
        return false;
    for (size_t i = 4; i + 1 < n; ++i) if (d[i] & 0x80) return false;
    const uint8_t m = d[4];
    if (!((m >= 1 && m <= (uint8_t)CardMessage::Check) || (m >= (uint8_t)CardMessage::Entries && m <= (uint8_t)CardMessage::Changed)))
        return false;
    out.message = (CardMessage)m;
    out.id = ((unsigned)d[5] << 7) | d[6];
    return unpack7(d + kCardHead, n - kCardHead - 1, out.payload, kCardPayload, out.size);
}

// ── Payloads ────────────────────────────────────────────────────────────────

size_t encodePath(uint8_t* out, const std::string& path)
{
    const size_t n = std::min(path.size(), kCardPath);
    std::memcpy(out, path.data(), n);
    return n;
}
bool decodePath(const uint8_t* d, size_t n, std::string& path)
{
    std::string p(reinterpret_cast<const char*>(d), n);
    if (!cardMirrored(p)) return false;
    path = std::move(p);
    return true;
}

size_t encodeGet(uint8_t* out, uint32_t offset, uint32_t length, const std::string& path)
{
    put32(out, offset);
    put32(out + 4, length);
    return 8 + encodePath(out + 8, path);
}
bool decodeGet(const uint8_t* d, size_t n, uint32_t& offset, uint32_t& length, std::string& path)
{
    if (n < 8 || !decodePath(d + 8, n - 8, path)) return false;
    offset = get32(d);
    length = get32(d + 4);
    return true;
}

size_t encode(uint8_t* out, const CardDone& s)
{
    out[0] = (uint8_t)s.status;
    put32(out + 1, s.size); put32(out + 5, s.modified); put32(out + 9, s.crc);
    return 13;
}
bool decode(const uint8_t* d, size_t n, CardDone& out)
{
    if (n < 13 || d[0] > (uint8_t)CardStatus::Busy) return false;
    out = {(CardStatus)d[0], get32(d + 1), get32(d + 5), get32(d + 9)};
    return true;
}

size_t encodeChange(uint8_t* out, CardChange change, uint32_t size, const std::string& path)
{
    out[0] = (uint8_t)change;
    put32(out + 1, size);
    return 5 + encodePath(out + 5, path);
}
bool decodeChange(const uint8_t* d, size_t n, CardChange& change, uint32_t& size, std::string& path)
{
    if (n < 5 || d[0] > (uint8_t)CardChange::Lost) return false;
    if ((CardChange)d[0] != CardChange::Lost && !decodePath(d + 5, n - 5, path)) return false;
    change = (CardChange)d[0];
    size = get32(d + 1);
    return true;
}

bool encodeEntry(uint8_t* out, size_t& at, size_t max, const CardEntry& e)
{
    const size_t head = e.folder ? 2 : 10, n = e.name.size();
    if (n > kCardPath || at + head + n > max) return false;
    out[at++] = e.folder ? 0 : 1;
    if (!e.folder) { put32(out + at, e.size); put32(out + at + 4, e.modified); at += 8; }
    out[at++] = (uint8_t)n;
    std::memcpy(out + at, e.name.data(), n);
    at += n;
    return true;
}
bool decodeEntry(const uint8_t* d, size_t n, size_t& at, CardEntry& e)
{
    if (at >= n || d[at] > 1) return false;
    CardEntry r;
    size_t i = at;
    r.folder = d[i++] == 0;
    if (!r.folder) {
        if (i + 8 > n) return false;
        r.size = get32(d + i); r.modified = get32(d + i + 4);
        i += 8;
    }
    if (i >= n) return false;
    const size_t len = d[i++];
    if (i + len > n) return false;
    r.name.assign(reinterpret_cast<const char*>(d + i), len);
    // A name is one part of a path, and as good as a path has to be.
    if (r.folder ? !cardMirrored(r.name) : r.name.find('/') != std::string::npos || !cardMirrored("/SONGS/" + r.name)) return false;
    at = i + len;
    e = std::move(r);
    return true;
}

} // namespace crosspad::live
