// Whether a game that ended had shown anything: a game that is refused a texture often ends by itself, politely, with status 0.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>

namespace encore {
struct Outcome {
  std::atomic<bool> refused{false};       // a texture for its pictures
  std::atomic<unsigned long> frames{0};  // SteamVR took
  static constexpr int kNoPicture = 3;
  // What the engine's own status is, for the game's.
  int status(int games) const { return games == 0 && refused && frames == 0 ? kNoPicture : games; }
};
inline Outcome& outcome() {
  static Outcome o;
  return o;
}
}  // namespace encore
