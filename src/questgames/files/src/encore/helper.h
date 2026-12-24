// The two things the engine asks of SteamVR that OpenXR has no word for, done by vrdash (src/steamvr-quest1), a program of its own:
// which application this process is (its name and pictures), and the dashboard closed at the game's first frame.
// encore-cli names vrdash in ENCORE_VRDASH; without it (tools/headset-dev/questgames/try.sh) nothing is done.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "encore/fixed_addresses.h"

extern char** environ;

namespace encore {
// vrdash with `args`: its pid, 0 when there is none or it did not start. Without what was preloaded into the engine.
inline pid_t start_vrdash(const std::vector<std::string>& args) {
  const char* program = std::getenv("ENCORE_VRDASH");
  if (!program || !*program) return 0;
  std::vector<char*> argv{const_cast<char*>(program)}, envp;
  for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);
  for (char** e = environ; *e; ++e)
    if (!std::string_view(*e).starts_with("LD_PRELOAD=")) envp.push_back(*e);
  envp.push_back(nullptr);
  const FixedAddresses outside_the_games;
  pid_t pid = 0;
  return posix_spawnp(&pid, program, nullptr, nullptr, argv.data(), envp.data()) ? 0 : pid;
}

// Waits for it, at most `limit`: a SteamVR that does not answer holds no game up.
inline void wait_helper(pid_t pid, std::chrono::milliseconds limit) {
  const auto until = std::chrono::steady_clock::now() + limit;
  while (pid > 0 && waitpid(pid, nullptr, WNOHANG) == 0 && std::chrono::steady_clock::now() < until)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

// Before this process connects to SteamVR: which application it is. Without it SteamVR waits 2.1 s for someone to say
// ("Timed out waiting for a good app key", 2026-12-24) and takes the key of the Steam entry the start came from.
inline pid_t identify_to_steamvr() {
  const char *key = std::getenv("ENCORE_VR_KEY"), *manifest = std::getenv("ENCORE_VR_MANIFEST");
  if (!key || !*key || !manifest || !*manifest) return 0;
  return start_vrdash({"identify", std::to_string(getpid()), key, manifest});
}

// At a game's first frame, once: the dashboard it was started from is closed if it is open (vrdash close), and never again,
// as the player may open it over the game. Nothing waits for it.
inline void close_dashboard_once() {
  static std::atomic_flag done;
  if (done.test_and_set()) return;
  if (const pid_t pid = start_vrdash({"close"})) std::thread([pid] { wait_helper(pid, std::chrono::seconds(10)); }).detach();
}
}  // namespace encore
