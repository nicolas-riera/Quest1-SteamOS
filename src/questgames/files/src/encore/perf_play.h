// perf_play.h: what encore-cli does of the performance reports (docs/game-reports.md): a game's counting from its start to its
// report, the commands of `encore-cli reports`, and the summary of everybody's reports. Without a server's address nothing here
// asks, counts, writes or sends anything. The address is the constructor's: the program gives it kReportsUrl, the tests their own.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <sys/stat.h>

#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

#include "encore/perf_send.h"

namespace encore {
// The version of SteamOS in a report: the release's number, else the commit's first 7 characters.
inline std::string system_version(const std::string& release, const std::string& commit) {
  return release.empty() ? commit.substr(0, 7) : release;
}
inline std::string first_word(const std::filesystem::path& file) {
  std::ifstream in(file);
  std::string s;
  in >> s;
  return s;
}
// Whether the file was written since: q1-ptprovider touches /dev/shm/quest1-roomview.shown while the room view is shown.
inline bool touched_since(const char* file, std::time_t since) {
  struct stat st{};
  return stat(file, &st) == 0 && st.st_mtime >= since;
}

inline constexpr std::time_t kSummaryAge = 3600;
// GETs an address into a file
using Get = std::function<bool(const std::string& url, const std::filesystem::path& file)>;

class Reporting {
 public:
  explicit Reporting(std::filesystem::path data, std::string url = kReportsUrl)
      : url_(std::move(url)), data_(std::move(data)), reports_(data_) {}

  bool available() const { return !url_.empty(); }
  const std::string& url() const { return url_; }
  const Reports& reports() const { return reports_; }
  // "yes", "no", "nothing" (not asked yet); nullptr without a server: there is nothing to ask.
  const char* word() const {
    if (!available()) return nullptr;
    const auto said = reports_.said();
    return said == Said::yes ? "yes" : said == Said::no ? "no" : "nothing";
  }
  bool say(bool yes) const { return available() && reports_.say(yes); }
  void send(const Post& post) const { reports_.send(url_, post); }

  // Before an engine's start: the file it counts into (its ENCORE_PERF), or nothing. `local`: brought as an APK, never reported.
  std::string begin(bool local, int pid, const std::string& shm = "/dev/shm") const {
    if (!available() || local || reports_.said() != Said::yes) return {};
    const auto file = shm + "/encore-perf-" + std::to_string(pid);
    return perf_create(file) ? file : std::string();
  }
  // The engine that counted into `file` has ended: true when its report waits to be sent. `games`: false when how it ended
  // says nothing of the game (SteamVR went away, Meta refused it), and nothing is reported.
  bool end(const std::string& file, ReportFacts facts, int status, bool asked, bool for_memory, bool games = true) const {
    if (file.empty()) return false;
    Perf counted;
    if (!perf_take(file, counted) || !games || !available()) return false;
    const auto id = reports_.id();
    if (!id || reports_.said() != Said::yes) return false;  // switched off while the game ran
    facts.end = perf_end(status, asked, for_memory);
    const auto text = report_text(*id, facts, &counted);
    return text && reports_.keep(*text);
  }

  // The summary's text as it was last fetched, fetched anew when the last try is an hour old or more. Only after a yes: nobody
  // else's address reaches the server.
  std::optional<std::string> summary(const Get& get, std::time_t now) const {
    if (!available() || word() != std::string("yes")) return std::nullopt;
    const auto file = data_ / "summary.json", tried = data_ / "summary.tried";
    std::time_t last = 0;
    std::ifstream(tried) >> last;
    if (now - last >= kSummaryAge || last > now) {
      std::error_code e;
      std::filesystem::create_directories(data_, e);
      write_private(tried, std::to_string(now) + "\n");
      const auto part = data_ / "summary.new";
      if (get(url_ + "/v1/summary", part)) std::filesystem::rename(part, file, e);
    }
    std::ifstream in(file);
    if (!in) return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(in), {});
  }

 private:
  std::string url_;
  std::filesystem::path data_;
  Reports reports_;
};
}  // namespace encore
