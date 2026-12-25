// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// What the live channels' frames have in common (LiveState.cpp, CardWire.cpp).

#include <cstddef>
#include <cstdint>
#include <string>

namespace crosspad::live {

/// @p v in @p n bytes of 7 bits, the high ones first.
inline void put7(uint8_t* p, uint32_t v, int n) { for (int i = n - 1; i >= 0; --i) { p[i] = v & 0x7F; v >>= 7; } }

/// 8-bit bytes in 7-bit groups: a byte of high bits, then up to seven low ones. The length written.
inline size_t pack7(uint8_t* out, const uint8_t* d, size_t n)
{
    size_t at = 0;
    for (size_t i = 0; i < n; i += 7) {
        const size_t m = n - i < 7 ? n - i : 7;
        uint8_t hi = 0;
        for (size_t k = 0; k < m; ++k) hi |= (uint8_t)((d[i + k] >> 7) << k);
        out[at++] = hi;
        for (size_t k = 0; k < m; ++k) out[at++] = d[i + k] & 0x7F;
    }
    return at;
}

/// Back again; false when it is more than @p max bytes. Every @p d is below 0x80.
inline bool unpack7(const uint8_t* d, size_t n, uint8_t* out, size_t max, size_t& size)
{
    size = 0;
    for (size_t i = 0; i < n;) {
        const uint8_t hi = d[i++];
        for (int k = 0; k < 7 && i < n; ++k, ++i) {
            if (size == max) return false;
            out[size++] = (uint8_t)(d[i] | (((hi >> k) & 1) << 7));
        }
    }
    return true;
}

/// Bytes of the UTF-8 character at @p i; 0 when there is none.
inline size_t utf8Length(const std::string& s, size_t i)
{
    const uint8_t c = (uint8_t)s[i];
    if (c < 0x80) return 1;
    const size_t n = c >= 0xC2 && c < 0xE0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
    if (!n || i + n > s.size()) return 0;
    for (size_t k = 1; k < n; ++k) if (((uint8_t)s[i + k] & 0xC0) != 0x80) return 0;
    const uint8_t d = (uint8_t)s[i + 1];   // no overlong forms, no surrogates, nothing past U+10FFFF
    if ((c == 0xE0 && d < 0xA0) || (c == 0xED && d > 0x9F) || (c == 0xF0 && d < 0x90) || (c == 0xF4 && d > 0x8F)) return 0;
    return n;
}

} // namespace crosspad::live
