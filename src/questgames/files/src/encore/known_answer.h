// known_answer.h: a piece of work whose files are all as they were the last time (patches/58-known-conversion.patch and 59-trust-once.patch,
// docs/quest-games.md, "What a game's Java costs at its start").
//
// The converter of a game's Java code keeps what it made, but it is a Java program of its own: at each start of a game it was started, read the APK,
// the jar that it had made and the engine's own again for their hashes, and said that nothing was to be done. The certificates that a game's own
// code trusts were written again at each start too, 237 files of them. A file whose size, times and place on the disk are the same is the same
// file: nobody can put an earlier ctime on one (2026-12-28).
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <sys/stat.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace encore {
class KnownAnswer {
 public:
  struct Answer {
    int code = 0;
    std::string text;
  };
  // `file`: where the answer is kept. `asked`: what it is about; `reads`: the files that it depends on.
  KnownAnswer(std::filesystem::path file, const std::string& asked, std::vector<std::string> reads)
      : file_(std::move(file)), asked_(asked), reads_(std::move(reads)), before_(state(reads_)) {}

  // The last answer, when what was read for it and the two things that it made (files, or a folder: its list of names) are as they were.
  std::optional<Answer> answer() const {
    std::ifstream in(file_, std::ios::binary);
    std::string code, made, too;
    if (before_.empty() || !std::getline(in, code) || !std::getline(in, made) || !std::getline(in, too)) return std::nullopt;
    const std::string rest{std::istreambuf_iterator<char>(in), {}}, now = whole(made, too);
    if (now.empty() || !rest.starts_with(now) || (code != "0" && code != "2")) return std::nullopt;
    return Answer{code[0] - '0', rest.substr(now.size())};
  }
  // An answer just given. Not kept when a file that it read changed meanwhile.
  void keep(const Answer& answer, const std::string& made, const std::string& too) const {
    std::error_code ec;
    std::filesystem::remove(file_, ec);
    const auto now = whole(made, too);
    if (now.empty() || state(reads_) != before_) return;
    auto half = file_;
    half += ".new";
    std::ofstream out(half, std::ios::binary | std::ios::trunc);
    out << answer.code << '\n' << made << '\n' << too << '\n' << now << answer.text;
    out.close();
    if (out) std::filesystem::rename(half, file_, ec);
  }

 private:
  // Empty when one is not there.
  static std::string state(const std::vector<std::string>& files) {
    std::string all;
    for (const auto& path : files) {
      struct stat s;
      if (::stat(path.c_str(), &s) || !(S_ISREG(s.st_mode) || S_ISDIR(s.st_mode))) return {};
      all += path;
      for (const long long v : {(long long)s.st_dev, (long long)s.st_ino, (long long)s.st_size, (long long)s.st_mtim.tv_sec, (long long)s.st_mtim.tv_nsec,
                                (long long)s.st_ctim.tv_sec, (long long)s.st_ctim.tv_nsec})
        all += ' ' + std::to_string(v);
      all += '\n';
    }
    return all;
  }
  std::string whole(const std::string& made, const std::string& too) const {
    const auto both = state({made, too});
    return before_.empty() || both.empty() ? std::string() : asked_ + '\n' + before_ + both + '\n';
  }
  std::filesystem::path file_;
  std::string asked_;
  std::vector<std::string> reads_;
  std::string before_;
};
}  // namespace encore
