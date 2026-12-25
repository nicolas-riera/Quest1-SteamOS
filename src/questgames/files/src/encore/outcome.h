// Whether a game that ended had shown anything: a game that is refused a texture often ends by itself, politely, with status 0.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>

namespace encore {
struct Outcome {
  std::atomic<bool> refused{false};       // a texture for its pictures
  std::atomic<unsigned long> frames{0};  // SteamVR took
  static constexpr int kNoPicture = 3;
  static constexpr int kStandsStill = 4;  // ended in its own collector (still.h)
  // What the engine's own status is, for the game's.
  int status(int games) const { return games == 0 && refused && frames == 0 ? kNoPicture : games; }
  // Whether encore-cli starts it again by itself: once, and only a game that had no time to get anywhere.
  static bool again(int status, long seconds, int starts) { return status == kStandsStill && seconds < 180 && starts == 1; }
};
inline Outcome& outcome() {
  static Outcome o;
  return o;
}
}  // namespace encore
