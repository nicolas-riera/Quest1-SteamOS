// A game's first start did the work of its installation: its Java code is converted for the JVM and verified, 7 s for a small game and
// minutes for YouTube VR (16 MB of it), with nothing to see meanwhile (2026-12-27: people closed it after 120 and 270 s). The engine has a
// mode for that work alone, `--prepare`, at the priority of what may wait. `encore-cli prepare ID` runs it, started when an installation has
// ended: one game at a time (two at once left 124 MB available), and not beside another game, which needs the memory more: it is stopped as one
// starts and begun again after it. A start of the game itself waits for what is left. tests/test_encore.py compiles this alone.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <signal.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace encore {
// Whether a stream or a Windows game runs: after an update of the engine all the games are prepared, some minutes with 550 MB, 150 s after the
// headset's start (2026-12-30). /proc has 15 letters of a name.
inline bool played_beside(const std::filesystem::path& proc = "/proc") {
  std::error_code none;
  for (std::filesystem::directory_iterator at(proc, none), end; !none && at != end; at.increment(none)) {
    const std::string pid = at->path().filename().string();
    if (pid.find_first_not_of("0123456789") != std::string::npos) continue;
    std::string name;
    std::getline(std::ifstream(at->path() / "comm"), name);
    if (name == "vrlink" || name == "streaming_clien" || name.rfind("wineserver", 0) == 0) return true;
  }
  return false;
}
// Whether no other game than `id` runs, and no stream. encore-run writes the process of `encore-cli play ID` into the file, which stays when that was killed.
inline bool may_prepare(const std::string& id, const char* runtime = std::getenv("XDG_RUNTIME_DIR"), const std::filesystem::path& proc = "/proc") {
  if (played_beside(proc)) return false;
  long pid = 0;
  if (runtime) std::ifstream(std::filesystem::path(runtime) / "encore-game") >> pid;
  if (pid <= 0) return true;
  std::ifstream in(proc / std::to_string(pid) / "cmdline", std::ios::binary);
  const std::string line{std::istreambuf_iterator<char>(in), {}};
  std::vector<std::string> words;
  for (std::size_t at = 0; at < line.size(); at += words.back().size() + 1) words.emplace_back(line.c_str() + at);
  return words.size() < 3 || words[0].find("encore-cli") == std::string::npos || words[1] != "play" || words[2] == id;
}
// Whether nobody wears the headset: Monado keeps this file meanwhile. All the games at once, after an update of the engine, wait for that: with the converter at
// work the view fell from 90 pictures a second to 69-84, whatever its priority (2026-12-30: 315 to 566 late in 22 s, none without it). A game that was just
// installed does not wait: somebody wants to play it.
inline bool nobody_wears(const std::filesystem::path& unworn = "/tmp/quest1-unworn") {
  std::error_code none;
  return std::filesystem::exists(unworn, none);
}
// The engine's arguments. `account`: as for a start, empty without one.
inline std::vector<std::string> prepare_words(const std::filesystem::path& game, const std::string& package, const std::string& account,
                                              const std::filesystem::path& data, int parent) {
  std::vector<std::string> words{"--prepare", "--game", game.string(), "--package", package, "--parent-pid", std::to_string(parent),
                                 "--log", (data / "logs" / (package + ".prepare.log")).string()};
  if (!account.empty()) words.insert(words.end(), {"--account", account});
  return words;
}
// Ends what this process started and what those started, but not itself: the converter is the engine's grandchild, and went on alone with its
// 550 MB when the engine had ended. Only for a process that has a group of its own, as spawn_alone gives it.
inline void end_the_others() {
  if (getpgrp() != getpid()) return;
  struct sigaction not_me {}, before {};
  not_me.sa_handler = SIG_IGN;
  sigaction(SIGTERM, &not_me, &before);
  kill(0, SIGTERM);
  sigaction(SIGTERM, &before, nullptr);
}
}  // namespace encore
