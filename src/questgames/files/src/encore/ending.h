// What encore-cli says of a game that is over, and how it ends an engine that does not end.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <dirent.h>
#include <signal.h>
#include <sys/stat.h>

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "encore/rules.h"

namespace encore {
// The engine's own errors and warnings in a game's log ("<seconds> <thread> <level> [<tag>] <text>"). The game writes there too: Beat Saber's
// "OpenXR runtime name: Oculus" made each of its ends one where "SteamVR does not answer" (2026-12-25).
inline std::string engine_errors(std::string_view log) {
  constexpr std::string_view tags[] = {"runtime", "launch", "xr", "gfx", "gfx-xr", "xr-upload", "egl", "gles", "memory", "vulkan-fault", "vrapi-vulkan", "encore"};
  std::string out;
  while (!log.empty()) {
    const auto end = log.find('\n');
    const auto line = log.substr(0, end);
    log = end == log.npos ? std::string_view{} : log.substr(end + 1);
    auto open = line.find(" E [");
    if (open == line.npos) open = line.find(" W [");
    if (open == line.npos) continue;
    const auto close = line.find("] ", open);
    if (close == line.npos) continue;
    const auto tag = line.substr(open + 4, close - open - 4);
    for (auto t : tags)
      if (t == tag) {
        out.append(line).push_back('\n');
        break;
      }
  }
  return out;
}

struct Ending {
  int status = 0;            // the engine's
  bool asked = false;        // encore-cli was asked to end it
  bool for_memory = false;   // q1-memguard ended it
  bool steamvr_runs = false;
};
// The word for the user, or nullptr: there is nothing to say about a game that somebody closed. SIGKILL is SteamVR's, 5 s after its "Quit"
// to an app that is still there, or q1-memguard's.
inline const char* ending_word(const Ending& e, std::string_view log) {
  if (!e.status || e.asked) return nullptr;
  if (e.status == 128 + SIGKILL) return e.for_memory ? "memory" : nullptr;
  const char* word = error_word(engine_errors(log), "stopped");
  return e.steamvr_runs && std::string_view(word) == "headset" ? "stopped" : word;
}

// The note of the starts that failed with the headset's own OpenGL driver (gfx/native_gles_rules.h), as it was before this start: a game that
// somebody closed, SteamVR, q1-memguard or itself says nothing of the driver. One that showed pictures has no note left.
inline void take_back_note(const Ending& e, const std::filesystem::path& note, const std::string& before) {
  std::error_code none;
  if (!(e.asked || !e.status || e.status == 128 + SIGKILL) || !std::filesystem::exists(note, none)) return;
  if (before.empty()) std::filesystem::remove(note, none);
  else std::ofstream(note, std::ios::trunc) << before;
}
inline std::string note_of(const std::filesystem::path& note) {
  std::ifstream in(note);
  return {std::istreambuf_iterator<char>(in), {}};
}

struct Program {
  pid_t pid = 0, parent = 0;
  std::string name;
};
inline std::vector<Program> programs(const std::string& proc = "/proc") {
  std::vector<Program> out;
  DIR* d = opendir(proc.c_str());
  if (!d) return out;
  while (const dirent* e = readdir(d)) {
    const pid_t pid = pid_t(std::atol(e->d_name));
    if (pid <= 0) continue;
    std::ifstream in(proc + "/" + e->d_name + "/stat");
    std::string line;
    std::getline(in, line);
    const auto open = line.find('('), close = line.rfind(')');
    if (open == line.npos || close == line.npos || close + 4 >= line.size()) continue;
    out.push_back({pid, pid_t(std::atol(line.c_str() + close + 4)), line.substr(open + 1, close - open - 1)});
  }
  closedir(d);
  return out;
}
inline bool steamvr_runs(const std::string& proc = "/proc") {
  for (const auto& p : programs(proc))
    if (p.name == "vrserver") return true;
  return false;
}
// The engine is two processes: the game's, in a group of its own, and the one that looks after it, which encore-cli started.
inline void kill_engine(pid_t started_by, const std::string& name = "encore-engine") {
  const auto all = programs();
  for (const auto& keeper : all) {
    if (keeper.parent != started_by || keeper.name != name) continue;
    for (const auto& game : all)
      if (game.parent == keeper.pid) kill(game.pid, SIGKILL);
    kill(keeper.pid, SIGKILL);
  }
}
// q1-memguard leaves this file when it ends a program (src/memguard)
inline bool ended_for_memory(time_t since, const char* file = "/run/q1-memguard-ended") {
  struct stat st{};
  return stat(file, &st) == 0 && st.st_mtime >= since;
}
}  // namespace encore
