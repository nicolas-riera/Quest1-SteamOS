// The saves that the PC app put back (docs/quest-games.md, "The saves of the games"): device/quest1-saves.py leaves them in
// <Encore>/saves/PACKAGE, and the game takes them here at its next start, when the account that plays is known. What the game had is moved to
// <Encore>/saves-kept, never deleted by this start; of each game the two last ones stay.
// tests/test_quest_saves.py compiles this alone.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <ctime>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace encore::saves {
namespace fs = std::filesystem;

// "PACKAGE-20261224-150200", and "-1" behind it when there are two in one second.
inline bool copy_of(std::string_view name, std::string_view package) {
  if (!name.starts_with(package) || name.size() < package.size() + 16) return false;
  const auto rest = name.substr(package.size());
  for (std::size_t i = 0; i < rest.size(); ++i)
    if (rest[i] == '-' ? i != 0 && i != 9 && i != 16 : rest[i] < '0' || rest[i] > '9') return false;
  return rest[0] == '-' && rest[9] == '-';
}

inline bool real_folder(const fs::path& p) {
  std::error_code none;
  return fs::is_directory(fs::symlink_status(p, none));
}

// The game's own folder in the engine: `root` (its runtime/hle/libc/vfs.cpp has the same places). True when there were saves to take.
// Each part is moved whole, so a start that is cut goes on with what is left at the next one.
inline bool take(const fs::path& encore, const fs::path& root, const std::string& package) {
  const auto from = encore / "saves" / package;
  if (!real_folder(from)) return false;
  std::vector<std::pair<fs::path, fs::path>> parts;  // (what came, its place)
  const auto below = [&](const fs::path& area, const fs::path& to) {
    if (!real_folder(from / area)) return;
    for (const auto& e : fs::directory_iterator(from / area)) parts.emplace_back(e.path(), to / e.path().filename());
  };
  below("data", root / "external-data");
  if (real_folder(from / "shared")) parts.emplace_back(from / "shared", root / "external" / package);
  // (what else is in that folder is the engine's own)
  for (const char* name : {"files", "shared_prefs", "databases", "no_backup"})
    if (real_folder(from / "private" / name)) parts.emplace_back(from / "private" / name, root / name);

  fs::path kept;
  for (const auto& [come, to] : parts) {
    fs::create_directories(to.parent_path());
    const auto there = fs::symlink_status(to);
    if (fs::is_directory(there) && fs::is_empty(to)) {
      fs::remove(to);
    } else if (fs::exists(there)) {
      if (kept.empty()) {
        char stamp[32];
        const auto now = std::time(nullptr);
        std::strftime(stamp, sizeof stamp, "-%Y%m%d-%H%M%S", std::localtime(&now));
        kept = encore / "saves-kept" / (package + stamp);
        for (int n = 1; fs::exists(kept); ++n) kept = encore / "saves-kept" / (package + stamp + "-" + std::to_string(n));
      }
      const auto old = kept / fs::relative(come, from);
      fs::create_directories(old.parent_path());
      fs::rename(to, old);
    }
    fs::rename(come, to);
  }
  fs::remove_all(from);
  if (!kept.empty()) {
    std::vector<fs::path> copies;
    for (const auto& e : fs::directory_iterator(encore / "saves-kept"))
      if (copy_of(e.path().filename().string(), package)) copies.push_back(e.path());
    std::ranges::sort(copies);
    for (std::size_t i = 0; i + 2 < copies.size(); ++i) fs::remove_all(copies[i]);
  }
  return !parts.empty();
}
}  // namespace encore::saves
