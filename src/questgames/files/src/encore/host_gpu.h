// A SteamVR that has only just started does not name its GPU yet (docs/quest-games.md, "A game started with SteamVR"):
// the engine asks again instead of taking the only one there is, because without that answer no session is made.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <thread>

namespace encore {
// 34 s after SteamVR's start a game worked (2026-12-25); one that asked at once has waited as long by then
inline constexpr std::chrono::milliseconds kHostGpuWait{35'000};
inline constexpr std::chrono::milliseconds kHostGpuAgain{250};

struct HostGpu {
  int result;
  std::chrono::milliseconds waited;
};

// `ask` gives an XrResult; `later` says which failures are worth another question.
template <class Clock = std::chrono::steady_clock, class Ask, class Later, class Sleep>
HostGpu ask_host_gpu(Ask&& ask, Later&& later, Sleep&& sleep) {
  const auto began = Clock::now();
  for (;;) {
    const int result = ask();
    const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - began);
    if (result >= 0 || !later(result) || waited >= kHostGpuWait) return {result, waited};
    sleep(kHostGpuAgain);
  }
}

}  // namespace encore
