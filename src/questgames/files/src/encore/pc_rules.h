// The decisions of pc_games.h that need neither Meta nor a headset: tests/test_metapc.py compiles them alone.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace encore::pc {
// The one server that the games' files come from, and the only one that may see an address with the account's token in it.
constexpr bool delivery(std::string_view url) {
  constexpr std::string_view start = "https://securecdn.oculus.com/";
  return url.starts_with(start) && std::ranges::all_of(url, [](char c) { return c > ' ' && c <= '~'; });
}

constexpr bool checksum(std::string_view s) {
  return s.size() == 64 && std::ranges::all_of(s, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

// A file of Meta's list ("bin\win_x64\Climb.exe") as a path below the game's folder; empty when it would be anywhere else.
inline std::string place(std::string name) {
  std::ranges::replace(name, '\\', '/');
  if (name.empty() || name.front() == '/' || name.find(':') != name.npos || name.find('\0') != name.npos) return {};
  for (std::size_t at = 0; at <= name.size();) {
    const auto end = std::min(name.find('/', at), name.size());
    const auto part = std::string_view(name).substr(at, end - at);
    if (part.empty() || part == "." || part == "..") return {};
    at = end + 1;
  }
  return name;
}

constexpr bool windows_program(std::string_view name) {
  return name.size() > 4 && std::ranges::equal(name.substr(name.size() - 4), std::string_view(".exe"), {}, [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; });
}

// Where the packed bytes of a ZIP's first file begin, when it is packed as all of Meta's are (deflate); 0: it is not that.
constexpr std::size_t first_in_zip(std::string_view z) {
  const auto two = [&](std::size_t at) { return std::size_t(static_cast<unsigned char>(z[at])) | std::size_t(static_cast<unsigned char>(z[at + 1])) << 8; };
  if (z.size() < 30 || !z.starts_with("PK\x03\x04") || two(8) != 8) return 0;
  const auto at = 30 + two(26) + two(28);
  return at < z.size() ? at : 0;
}

// Meta's four libraries that a PC game looks for, as they are in its PC runtime (the package kRuntime): thin and signed by Meta, each passes every call on to
// a second file, "...Impl...", which is ours (src/metapc). They are never changed and never in the repository: each headset gets them from Meta.
inline constexpr std::string_view kRuntime = "3766757683456363";
struct Front {
  const char* name;
  std::uint64_t at, packed, size;
  std::string_view sha256;
};
inline constexpr Front kFronts[] = {
    {"LibOVRRT64_1.dll", 60328774, 95640, 195640, "f6941275692026b18666bb856d71fe1b19462017b2b2e556fe8df82461f493f5"},
    {"LibOVRRT32_1.dll", 60239948, 88752, 174648, "e6435a297861f781d952ba21fdf009bc7d36fdaad0f96e0d39d3b419e1783983"},
    {"LibOVRPlatform64_1.dll", 52275655, 93721, 250936, "c8f99087f457bed5c0549da82d7b976d6687017c72ddc25277babadaab16001b"},
    {"LibOVRPlatform32_1.dll", 52191984, 83591, 229944, "ca36012a2126ec7c579336488f18224330e1439ac12850432f2cec970ed5e4db"},
};
// bytes as a person reads them, rounded up: "11.6 GB"
inline std::string gigabytes(std::uint64_t bytes) {
  const auto tenths = bytes / 100000000 + (bytes % 100000000 ? 1 : 0);
  return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " GB";
}

}  // namespace encore::pc
