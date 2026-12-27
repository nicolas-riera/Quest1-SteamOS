// What an uninstalled game leaves beside its files: its folder, empty, in the games' and in the cache's, and the logs of its last two
// starts and of its preparation. Its saves stay, and so does the time a trial was played. tests/test_encore.py compiles it alone.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <string>
#include <system_error>

namespace encore {
// Only when no version of the package is installed any more. Nothing here is worth an error: what cannot go stays.
inline void remove_leftovers(const std::filesystem::path& data, const std::filesystem::path& games, const std::string& package) {
  std::error_code none;
  for (const auto& folder : {games / package, data / "cache" / package})
    if (std::filesystem::is_directory(std::filesystem::symlink_status(folder, none))) std::filesystem::remove(folder, none);  // an empty one
  // by their whole names: another package's may begin with this one's
  for (const char* end : {".log", ".prev.log", ".out", ".prev.out", ".prepare.log"}) std::filesystem::remove(data / "logs" / (package + end), none);
}
}  // namespace encore
