// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace crosspad {

/// CRC-32 (zlib's, ZIP's) of @p n more bytes: start with 0. Sixteen words of table.
uint32_t crc32(uint32_t crc, const uint8_t* p, size_t n);

} // namespace crosspad
