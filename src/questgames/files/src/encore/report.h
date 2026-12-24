// How often the log says where a game's time goes: the slow frames' paths, the busiest places, the counters.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstdlib>

namespace encore {
// A minute, or ENCORE_REPORT_SECONDS: a test on the headset is shorter than two minutes.
inline std::chrono::seconds report_every() {
  static const long seconds = [] {
    const char* wish = std::getenv("ENCORE_REPORT_SECONDS");
    const long n = wish ? std::strtol(wish, nullptr, 10) : 0;
    return n >= 5 && n <= 600 ? n : 60;
  }();
  return std::chrono::seconds(seconds);
}
}  // namespace encore
