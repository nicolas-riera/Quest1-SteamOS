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
// Whether no other game than `id` runs. encore-run writes the process of `encore-cli play ID` into the file, which stays when that was killed.
inline bool may_prepare(const std::string& id, const char* runtime = std::getenv("XDG_RUNTIME_DIR"), const std::filesystem::path& proc = "/proc") {
  long pid = 0;
  if (runtime) std::ifstream(std::filesystem::path(runtime) / "encore-game") >> pid;
  if (pid <= 0) return true;
  std::ifstream in(proc / std::to_string(pid) / "cmdline", std::ios::binary);
  const std::string line{std::istreambuf_iterator<char>(in), {}};
  std::vector<std::string> words;
  for (std::size_t at = 0; at < line.size(); at += words.back().size() + 1) words.emplace_back(line.c_str() + at);
  return words.size() < 3 || words[0].find("encore-cli") == std::string::npos || words[1] != "play" || words[2] == id;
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
