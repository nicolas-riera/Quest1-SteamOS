// first_touch.h: a controller that somebody holds is a touched one from the start (patches/45-first-touch.patch, docs/quest-games.md, "Hands").
//
// Meta's OVRInput knows no controller in use before a finger touches one, and a game may then take the player for one with free hands: Hand Physics Lab
// draws hands a quarter turn off their controllers (issue #218). Worn, 2026-12-27, it did so for the whole session. A finger that lies on the trigger is all
// it takes, so a hand that holds a controller says that a moment at a time, until the first real contact. The log tells of that one: a session
// in which none came shows that the buttons do not reach the game.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>

namespace encore {
inline constexpr std::int64_t kTouchFor = 250'000'000, kTouchEvery = 2'000'000'000;

struct FirstTouch {
  struct Hand {
    std::int64_t since = 0;  // it holds its controller since then; 0: it holds none
    bool contact = false;
  };
  std::array<Hand, 2> hands{};
  struct Said {
    bool touch = false;  // the trigger is touched, for the game
    bool first = false;  // the first real contact, now
    std::int64_t after = 0;
  };
  // Once per sync of a game that has the focus. `holds`: the hand has a controller, with a pose; `contact`: something on it is touched or pressed.
  Said update(std::int64_t now, int hand, bool holds, bool contact) {
    auto& h = hands[std::size_t(hand)];
    if (!holds) {
      h = {};
      return {};
    }
    if (!h.since) h.since = now;
    if (h.contact) return {};
    if (contact) {
      h.contact = true;
      return {false, true, now - h.since};
    }
    return {(now - h.since) % kTouchEvery < kTouchFor, false, 0};
  }
};
}  // namespace encore
