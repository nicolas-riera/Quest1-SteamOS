// free_hands.h: a hand that put its controller down, as an OpenXR game knows it from a Quest (patches/35-free-hands.patch, docs/quest-games.md).
//
// Our SteamVR driver gives a hand a Touch controller, whatever it holds: with the controller away it follows the tracked hand and a pinch is its trigger, so
// that every SteamVR game can be played without controllers. SteamVR therefore says "Touch controller" all along, and the engine, which hides the hands of
// somebody who holds controllers as a Quest does, hid them for good: Hand Physics Lab went on with its controllers in empty hands (worn, 2026-12-26).
// What does change is the device's render model: a tracked hand has none (a device of its own since 2026-12-30, docs/hand-tracking.md). A game that tracks hands is told then that the hand holds nothing, and hears of
// it by the event of a Quest. One that does not goes on with the pinch as its trigger.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace encore {
// How often SteamVR is asked: the answer may come from its server.
inline constexpr std::int64_t kFreeHandsEvery = 250'000'000;

struct FreeHands {
  std::array<bool, 2> free{};
  bool known = false;  // SteamVR has answered
  std::int64_t next_ns = 0;
  // `tracks`: the game has a hand tracker. `ask`, given what was, gives {known, left free, right free}. True when something changed. A hand that is
  // out of sight is no controller taken up: it stays what it was (worn, 2026-12-27: a game went over to controllers each time both hands were lost).
  template <class Ask>
  bool update(std::int64_t now_ns, bool tracks, Ask&& ask) {
    if (now_ns < next_ns) return false;
    next_ns = now_ns + kFreeHandsEvery;
    std::array<bool, 2> now{};
    if (tracks) {
      const std::array<bool, 3> said = ask(free);
      if (!said[0]) return false;  // (not known: as it was)
      known = true;
      now = {said[1], said[2]};
    }
    if (now == free) return false;
    free = now;
    return true;
  }
  // The hand holds a controller, as far as SteamVR says. Each finger that moves on a controller makes SteamVR give a "tracked hand" for a moment, the one
  // drawn around it. A VrApi game (patches/48-held-is-no-hand.patch) had its controller taken away for that hand, just as a button was pressed:
  // Phantom: Covert Ops never got the click of the thumbstick that it asks for (worn, 2026-12-26 and 27, issue #217).
  bool held(int hand) const { return known && !free[std::size_t(hand)]; }
};
}  // namespace encore
