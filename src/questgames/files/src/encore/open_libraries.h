// open_libraries.h: the handle that a 32-bit game has for each library that it opened (patches/54-one-handle.patch, docs/quest-games.md,
// "One library, one handle").
//
// dlopen() of a library that is open gives the same handle again on Android, and Unity tells its plugins apart by it. A 32-bit game cannot have
// the engine's pointer, so it gets a number for it, and got a new one each time: Unity took the Oculus plugin, which is opened from Java and from C#,
// for two, had each register its display, set up the first and started the second. That one waited for ever for what the first had been told, so
// POKER VR stood still before its first picture (2026-12-28).
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <map>

namespace encore {
// Under the loader's lock, as all of dlopen() is.
class OpenLibraries {
 public:
  // The handle of a library that was just opened: the one it has, or `made()` for the first time.
  template <class Make>
  std::uint32_t opened(const void* library, Make made) {
    auto& one = open_[library];
    if (!one.times) one.handle = made();
    if (!one.handle) return open_.erase(library), 0;
    ++one.times;
    return one.handle;
  }
  // One of its openings was closed: whether that was the last, and the handle is to be forgotten.
  bool closed(const void* library) {
    const auto at = open_.find(library);
    if (at == open_.end()) return true;
    if (--at->second.times) return false;
    open_.erase(at);
    return true;
  }

 private:
  struct One {
    std::uint32_t handle = 0;
    std::uint32_t times = 0;
  };
  std::map<const void*, One> open_;
};
}  // namespace encore
