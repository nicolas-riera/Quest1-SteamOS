// Which processors a game of the store has code for, before it is downloaded: Meta's answers do not say it, and an APK is a ZIP, whose
// list of members is at its end. Two small requests instead of gigabytes that could not run here (2026-12-25: a 32-bit game was refused
// at its start only). tests/test_encore_apk.py compiles it alone.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "encore/sideload_rules.h"

namespace encore {
// `size`: the APK's. `read` gives the bytes [offset, offset + length) of it, or throws. nullopt: this end is not a list that can be read.
inline std::optional<sideload::Code> code_of_apk(std::uint64_t size, const std::function<std::string(std::uint64_t, std::uint64_t)>& read) {
  constexpr std::uint64_t kEnd = 22, kEntry = 46, kComment = 0xffff;
  const auto number = [](std::string_view b, std::uint64_t at, int bytes) {
    std::uint64_t n = 0;
    for (int i = bytes; i-- > 0;) n = n << 8 | std::uint8_t(b[at + i]);
    return n;
  };
  if (size < kEnd) return std::nullopt;
  const auto from = size - std::min(size, kEnd + kComment);
  const auto tail = read(from, size - from);
  if (tail.size() != size - from) return std::nullopt;
  // the last record whose comment ends with the file: these four bytes may be in a comment too
  std::uint64_t end = tail.size() - kEnd + 1;
  while (end-- > 0)
    if (number(tail, end, 4) == 0x06054b50 && end + kEnd + number(tail, end + 20, 2) == tail.size()) break;
  if (end > tail.size()) return std::nullopt;
  const auto count = number(tail, end + 10, 2), length = number(tail, end + 12, 4), offset = number(tail, end + 16, 4);
  if (!count || length < count * kEntry || length > 16u << 20 || offset + length > from + end) return std::nullopt;
  const auto list = offset >= from ? tail.substr(offset - from, length) : read(offset, length);
  if (list.size() != length) return std::nullopt;
  sideload::Code code;
  std::uint64_t at = 0;
  for (std::uint64_t i = 0; i < count; ++i) {
    if (at + kEntry > length || number(list, at, 4) != 0x02014b50) return std::nullopt;
    const auto name = number(list, at + 28, 2), next = at + kEntry + name + number(list, at + 30, 2) + number(list, at + 32, 2);
    if (next > length) return std::nullopt;
    code.member(std::string_view(list).substr(at + kEntry, name));
    at = next;
  }
  return code;
}
}  // namespace encore
