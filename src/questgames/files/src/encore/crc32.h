// The CRC-32 that a ZIP holds, by the CPU's own instruction where it has one (this headset's CPU does). miniz's own goes by a
// table of 16 entries, and checking a game's libraries with it took 0.9 s at every start (2026-12-24).
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#ifdef __ARM_FEATURE_CRC32
#include <arm_acle.h>
#endif

namespace encore {
// `crc` of what came before (0 at the start), as zlib's crc32.
inline std::uint32_t crc32(std::uint32_t crc, const unsigned char* data, std::size_t size) {
  crc = ~crc;
#ifdef __ARM_FEATURE_CRC32
  for (; size >= 8; data += 8, size -= 8) {
    std::uint64_t word;
    std::memcpy(&word, data, 8);
    crc = __crc32d(crc, word);
  }
  while (size--) crc = __crc32b(crc, *data++);
#else
  while (size--) {
    crc ^= *data++;
    for (int i = 0; i < 8; ++i) crc = crc >> 1 ^ (0xedb88320u & (0u - (crc & 1)));
  }
#endif
  return ~crc;
}
}  // namespace encore
