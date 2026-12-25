// The decisions about an APK that its owner brings (docs/quest-games.md, "An APK file"): no file, no network, no account.
// tests/test_encore.py compiles them alone.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace encore::sideload {
// An app that was brought as a file is known by its package name, a game of the store by Meta's number.
constexpr bool local_id(std::string_view id) {
  return id.size() <= 200 && id.find('.') != id.npos && id.find("..") == id.npos && !id.empty() && id.front() != '.' &&
         id.back() != '.' && std::ranges::all_of(id, [](char c) {
           return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_';
         });
}

// A member of a ZIP that stays inside the folder it is written to.
constexpr bool safe_member(std::string_view name) {
  if (name.empty() || name.front() == '/' || name.find('\\') != name.npos || name.find('\0') != name.npos ||
      (name.size() > 1 && name[1] == ':'))
    return false;
  for (std::size_t at = 0; at <= name.size();) {
    const auto end = std::min(name.find('/', at), name.size());
    if (name.substr(at, end - at) == "..") return false;
    at = end + 1;
  }
  return true;
}

// Android's expansion file of this package: main.N.package.obb or patch.N.package.obb.
constexpr bool expansion_of(std::string_view name, std::string_view package) {
  if (name.starts_with("main.")) name.remove_prefix(5);
  else if (name.starts_with("patch.")) name.remove_prefix(6);
  else return false;
  if (!name.ends_with(".obb")) return false;
  name.remove_suffix(4);
  if (!name.ends_with(package) || name.size() <= package.size() + 1) return false;
  name.remove_suffix(package.size());
  if (name.back() != '.') return false;
  name.remove_suffix(1);
  return std::ranges::all_of(name, [](char c) { return c >= '0' && c <= '9'; });
}

// The engine runs arm64 code on the CPU itself and has no translator. An app with no native code at all is fine.
constexpr const char* cpu_refusal(bool arm64, bool arm32, bool other) {
  if (arm64) return nullptr;
  return arm32 ? "32-bit" : other ? "cpu" : nullptr;
}
// Which processors an APK has code for, by the names of its members.
struct Code {
  bool arm64 = false, arm32 = false, other = false;
  constexpr void member(std::string_view name) {
    if (!name.starts_with("lib/") || !name.ends_with(".so")) return;
    const auto abi = name.substr(4, name.find('/', 4) - 4);
    (abi == "arm64-v8a" ? arm64 : abi.starts_with("armeabi") ? arm32 : other) = true;
  }
  constexpr const char* refusal() const { return cpu_refusal(arm64, arm32, other); }
};

// Whether a list of com.oculus.supportedDevices ("quest|quest2", "all") has the Quest 1. No list: no restriction.
constexpr bool lists_quest1(std::string_view devices) {
  if (devices.empty()) return true;
  while (!devices.empty()) {
    const auto end = std::min(devices.find_first_of("|,; "), devices.size());
    const auto one = devices.substr(0, end);
    constexpr auto is = [](std::string_view a, std::string_view b) {
      return a.size() == b.size() && std::ranges::equal(a, b, [](char x, char y) { return (x | 32) == y; });
    };
    if (is(one, "quest") || is(one, "monterey") || is(one, "all")) return true;
    devices.remove_prefix(std::min(end + 1, devices.size()));
  }
  return false;
}
// A Quest 1 has Android 10 (API 29) and nothing later.
constexpr bool for_quest1(std::int32_t min_sdk, std::string_view devices) { return min_sdk <= 29 && lists_quest1(devices); }

// What Meta's store knows of a package.
enum class Listing { unknown, free, paid, unreachable };
enum class Owned { yes, no, unreachable };

// Without an answer: what carries Meta's platform library, which a game of the store asks its licence with, or Meta's own
// package names, is taken for a title of the store.
constexpr bool looks_sold(std::string_view package, bool platform_library) {
  return platform_library || package.starts_with("com.oculus.") || package.starts_with("com.meta.") ||
         package.starts_with("com.facebook.");
}

// Whether an APK may be installed: nullptr, or the word of the refusal. `library`: the signed-in account has a game of this
// package. `owned` is asked only of a paid one that is not there.
constexpr const char* refusal(Listing listing, bool library, bool signed_in, Owned owned, bool looks) {
  if (library) return nullptr;
  switch (listing) {
    case Listing::unknown:
    case Listing::free: return nullptr;
    case Listing::paid:
      if (!signed_in) return "sign-in-first";
      return owned == Owned::yes ? nullptr : owned == Owned::no ? "not-owned" : "offline";
    case Listing::unreachable: return looks ? "offline" : nullptr;
  }
  return "offline";
}
}  // namespace encore::sideload
