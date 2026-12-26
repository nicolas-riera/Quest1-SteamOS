// perf_send.h: the user's yes or no, the headset's random number, the reports that wait and their sending over https
// (docs/game-reports.md). Everything is in one folder, <Encore's data>/reports, mode 0700:
//   id        the number, 32 hex digits: there is one only after a yes
//   no        the user said no
//   queue/    at most 20 reports: NAME.json not tried, NAME.again tried once
// Nothing of it is ever written in a log.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <fcntl.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "encore/perf_report.h"

extern char** environ;

namespace encore {
// The server's address, "https://host" with no slash at its end. EMPTY until there is a server: nothing is then asked,
// counted, written nor sent.
inline constexpr const char* kReportsUrl = "";
inline constexpr std::size_t kWaiting = 20;

enum class Answer { taken, refused, later };  // refused: it would be refused again
enum class Said { nothing, yes, no };
// POSTs a file's JSON to an address
using Post = std::function<Answer(const std::string& url, const std::filesystem::path& file)>;

inline bool write_private(const std::filesystem::path& file, const std::string& text) {
  const auto part = file.string() + ".part";
  unlink(part.c_str());
  const int fd = open(part.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0) return false;
  const bool ok = write(fd, text.data(), text.size()) == ssize_t(text.size());
  close(fd);
  return ok && std::rename(part.c_str(), file.c_str()) == 0;
}

// 128 bits of the kernel's, and of nothing else.
inline std::optional<std::string> random_hex(std::size_t bytes = 16) {
  std::ifstream in("/dev/urandom", std::ios::binary);
  std::string out;
  for (std::size_t i = 0; i < bytes; ++i) {
    const int c = in.get();
    if (c < 0) return std::nullopt;
    out += "0123456789abcdef"[c >> 4];
    out += "0123456789abcdef"[c & 15];
  }
  return out;
}

class Reports {
 public:
  explicit Reports(std::filesystem::path data) : dir_(std::move(data) / "reports") {}

  std::optional<std::string> id() const {
    std::ifstream in(dir_ / "id");
    std::string s;
    std::getline(in, s);
    return report_headset(s) ? std::optional(s) : std::nullopt;
  }
  Said said() const {
    std::error_code e;
    return id() ? Said::yes : std::filesystem::exists(dir_ / "no", e) ? Said::no : Said::nothing;
  }
  // Yes: a number is made if there is none. No: the number and what waits go; the next yes makes another.
  bool say(bool yes) const {
    std::error_code e;
    std::filesystem::create_directories(dir_ / "queue", e);
    chmod(dir_.c_str(), 0700);
    if (yes) {
      std::filesystem::remove(dir_ / "no", e);
      if (id()) return true;
      const auto made = random_hex();
      return made && write_private(dir_ / "id", *made + "\n");
    }
    std::filesystem::remove(dir_ / "id", e);
    std::filesystem::remove_all(dir_ / "queue", e);
    return write_private(dir_ / "no", "");
  }

  // Keeps a report to be sent; the oldest goes when 20 wait.
  bool keep(const std::string& text) const {
    if (said() != Said::yes) return false;
    std::error_code e;
    std::filesystem::create_directories(dir_ / "queue", e);
    auto waiting = queue();
    for (std::size_t i = 0; i + kWaiting <= waiting.size(); ++i) std::filesystem::remove(waiting[i], e);
    const auto name = random_hex(8);
    return name && write_private(dir_ / "queue" / (*name + ".json"), text);
  }

  // What waits, oldest first.
  std::vector<std::filesystem::path> queue() const {
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> all;
    std::error_code e;
    for (const auto& f : std::filesystem::directory_iterator(dir_ / "queue", e)) {
      const auto kind = f.path().extension();
      if (kind == ".json" || kind == ".again") all.emplace_back(f.last_write_time(e), f.path());
    }
    std::sort(all.begin(), all.end());
    std::vector<std::filesystem::path> out;
    for (auto& f : all) out.push_back(std::move(f.second));
    return out;
  }

  // Sends what waits. A report gets two tries; without a network the rest is not tried.
  void send(const std::string& url, const Post& post) const {
    if (url.empty() || said() != Said::yes) return;
    const Held held(dir_ / "lock", LOCK_EX | LOCK_NB);
    if (!held) return;  // another one sends them: a game that ended as the one before was still being told
    std::error_code e;
    for (const auto& file : queue()) {
      const auto answer = post(url + "/v1/report", file);
      if (answer != Answer::later) {
        std::filesystem::remove(file, e);
        continue;
      }
      if (file.extension() == ".again")
        std::filesystem::remove(file, e);
      else
        std::filesystem::rename(file, std::filesystem::path(file).replace_extension(".again"), e);
      break;
    }
  }

  // Asks the server to delete every report of this number. True: it did.
  bool forget(const std::string& url, const Post& post) const {
    const auto mine = id();
    if (url.empty() || !mine) return false;
    const Held held(dir_ / "lock", LOCK_EX);  // not while a report is on its way: it would stay at the server
    const auto file = dir_ / "forget";
    if (!write_private(file, "{\"headset\":\"" + *mine + "\"}")) return false;
    const bool done = post(url + "/v1/forget", file) == Answer::taken;
    std::error_code e;
    std::filesystem::remove(file, e);
    if (done) std::filesystem::remove_all(dir_ / "queue", e);
    return done;
  }

 private:
  // One sender at a time, and no deleting beside it.
  struct Held {
    int fd;
    Held(const std::filesystem::path& file, int how) : fd(open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600)) {
      if (fd >= 0 && flock(fd, how)) close(fd), fd = -1;
    }
    Held(const Held&) = delete;
    ~Held() {
      if (fd >= 0) close(fd);
    }
    explicit operator bool() const { return fd >= 0; }
  };
  std::filesystem::path dir_;
};

// curl: https only, no redirection followed, no ~/.curlrc (-q, which must come first), five seconds at most. `words`: what
// else it is told; the answer's status, 0 without one. `protocols`: the tests' server has no TLS. Without what Encore's game
// has preloaded and its library path (encore-run): curl is the system's.
inline int curl_status(std::vector<std::string> words, const char* protocols) {
  int out[2];
  if (pipe(out)) return 0;
  for (int fd : out) fcntl(fd, F_SETFD, FD_CLOEXEC);
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, out[1], 1);
  posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
  words.insert(words.begin(), {"curl", "-q", "-s", "-w", "%{http_code}", "--max-time", "5", "--proto", protocols, "--user-agent", "encore"});
  std::vector<char*> args, env;
  for (auto& w : words) args.push_back(w.data());
  args.push_back(nullptr);
  for (char** e = environ; *e; ++e)
    if (std::strncmp(*e, "LD_PRELOAD=", 11) && std::strncmp(*e, "LD_LIBRARY_PATH=", 16)) env.push_back(*e);
  env.push_back(nullptr);
  pid_t pid = 0;
  const bool started = posix_spawnp(&pid, "curl", &actions, nullptr, args.data(), env.data()) == 0;
  posix_spawn_file_actions_destroy(&actions);
  close(out[1]);
  char code[8] = {};
  if (started) {
    std::size_t have = 0;
    for (ssize_t n; have < 3 && (n = read(out[0], code + have, 3 - have)) != 0;) {
      if (n < 0 && errno != EINTR) break;
      if (n > 0) have += std::size_t(n);
    }
    while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
    }
  }
  close(out[0]);
  return std::atoi(code);
}

// The number is in the file, not on the command line.
inline Answer curl_post(const std::string& url, const std::filesystem::path& file, const char* protocols = "=https") {
  const int status = curl_status({"-o", "/dev/null", "-H", "Content-Type: application/json", "--data-binary", "@" + file.string(), "--url", url},
                                 protocols);
  if (status == 204) return Answer::taken;
  return status == 400 || status == 413 ? Answer::refused : Answer::later;
}

inline constexpr std::uintmax_t kSummaryMost = 1 << 20;
// The summary into `file`: true when it came whole and is no larger than a megabyte.
inline bool curl_get(const std::string& url, const std::filesystem::path& file, const char* protocols = "=https") {
  std::error_code e;
  const int status = curl_status({"-o", file.string(), "--max-filesize", std::to_string(kSummaryMost), "--url", url}, protocols);
  const auto size = std::filesystem::file_size(file, e);
  if (status == 200 && !e && size <= kSummaryMost) return true;
  std::filesystem::remove(file, e);
  return false;
}

// Starts `program words...` on its own, in a session of its own: the sending goes on when the game's start is over.
inline bool spawn_alone(const std::string& program, std::vector<std::string> words) {
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  for (int fd = 0; fd < 3; ++fd) posix_spawn_file_actions_addopen(&actions, fd, "/dev/null", fd ? O_WRONLY : O_RDONLY, 0);
  posix_spawnattr_t attributes;
  posix_spawnattr_init(&attributes);
  posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSID);
  words.insert(words.begin(), program);
  std::vector<char*> args;
  for (auto& w : words) args.push_back(w.data());
  args.push_back(nullptr);
  pid_t pid = 0;
  const bool ok = posix_spawn(&pid, program.c_str(), &actions, &attributes, args.data(), environ) == 0;
  posix_spawnattr_destroy(&attributes);
  posix_spawn_file_actions_destroy(&actions);
  return ok;
}
}  // namespace encore
