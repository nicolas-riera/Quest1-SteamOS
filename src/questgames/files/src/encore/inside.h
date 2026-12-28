// inside.h: whether a game's path stays in the folder that it was mapped to, at the price of a look or two (patches/55-paths-once.patch,
// docs/quest-games.md, "What a file costs").
//
// Every open(), stat() and access() of a game asked twice for the real path of a file ten folders down, which looks at each folder of it for a link, from
// the root of the disk, for the game's folder and for the file. Only a link below the game's own folder can lead out of it. Before that each path was
// compared with nine folders of the headset, put together for it, in case it is one of theirs. Unity asks for thousands of files as it loads, most of
// them "in" its OBB file, where the answer is that there is nothing: 63 % of the time of Pistol Whip's loading thread at first (2026-12-28).
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <sys/stat.h>

#include <cerrno>
#include <filesystem>
#include <mutex>
#include <set>
#include <string>
#include <string_view>

namespace encore {
// `path` is `root` with names added, none of them "..". True: nothing below `root` is a link, so the file is where it says, or is not there at all.
// False: not known, and the real paths are to be compared.
inline bool no_link_below(const std::filesystem::path& root, const std::filesystem::path& path) {
  std::string_view top = root.native();
  while (top.size() > 1 && top.back() == '/') top.remove_suffix(1);
  std::string at = path.native();
  if (top.empty() || !at.starts_with(top)) return false;
  if (at.size() == top.size()) return true;
  if (top != "/" && at[top.size()] != '/') return false;
  for (std::size_t end = top.size(); end < at.size();) {
    end = at.find('/', end + 1);
    if (end == at.npos) end = at.size();
    const char kept = at[end];
    at[end] = 0;
    struct stat s;
    const int failed = ::lstat(at.c_str(), &s) ? errno : 0;
    if (end < at.size()) at[end] = kept;
    if (failed == ENOENT || failed == ENOTDIR) return true;  // nor is anything below it (ENOTDIR: below a file, and no link led to that)
    if (failed || S_ISLNK(s.st_mode)) return false;
  }
  return true;
}
// `rest` is a path in `folder` whose first name is one of the game's OBB files. True: it goes on below that name, and the name is a file, so nothing is
// there, whatever it says. Such a file neither comes nor goes while its game runs, so each is looked at once.
inline bool below_a_file(const std::filesystem::path& folder, std::string_view rest) {
  const auto end = rest.find('/');
  if (end == rest.npos || !end) return false;
  static std::mutex mutex;
  static std::set<std::string, std::less<>> files;
  std::lock_guard lock(mutex);
  const auto file = (folder / rest.substr(0, end)).native();
  if (files.contains(file)) return true;
  struct stat s;
  if (::stat(file.c_str(), &s) || !S_ISREG(s.st_mode)) return false;
  files.insert(file);
  return true;
}
// The first name of a full path as the system reads it, "home" of "/home/steamos"; none if that takes more than a look ("..", "//", "/./").
inline std::string_view first_name(std::string_view path) {
  if (path.size() < 2 || path[0] != '/' || path[1] == '/' || path[1] == '.' || path.find("/..") != path.npos) return {};
  return path.substr(1, path.find('/', 1) - 1);  // (npos - 1 is long enough too)
}
// True: `path` is a game's own (/storage/..., /data/...), as none of the headset's folders begins with the same name.
template <class Roots>
bool not_of_the_headset(std::string_view path, const Roots& roots) {
  const auto first = first_name(path);
  if (first.empty()) return false;
  for (const std::filesystem::path& root : roots) {
    if (root.empty()) continue;
    const auto its = first_name(root.native());
    if (its.empty() || its == first) return false;
  }
  return true;
}
}  // namespace encore
