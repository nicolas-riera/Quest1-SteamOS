// still.h: whether a game has stopped for good in its own collector (patches/26-stands-still.patch, docs/quest-games.md).
//
// A Unity game stops all its threads to look through its objects, one thread doing the work and the others waiting in a signal's
// handler. If the working thread then needs a lock that a stopped one holds, neither goes on, ever: seen once in some forty starts of
// Beat Saber, 35 s after the start, seven threads in the handler and the main one waiting on a lock (2026-12-25). The game cannot be
// helped out of it, nor played, nor saved. So it is ended, and encore-cli starts it again when it was only starting.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <optional>
#include <vector>

namespace encore {
struct GuestPlace {
  std::int32_t tid = 0;
  std::uint64_t pc = 0, sp = 0;
  bool main = false;       // the thread that draws the game's frames, its first
  bool suspended = false;  // in sigsuspend: a collector's handler waits there, nothing else a game does
  bool waiting = false;    // in a call of the system's
  bool operator==(const GuestPlace&) const = default;
};

class Still {
 public:
  static constexpr std::int64_t kFrom = 6, kFor = 6;  // seconds without a frame before the first look, and between the two
  // Asked every so often: `frames` so far, and how the threads stand (only asked for when it matters). True once.
  template <class Look>
  bool poll(std::int64_t now_s, std::uint64_t frames, bool excluded, Look look) {
    if (excluded || !frames || frames != frames_) {
      frames_ = frames;
      since_ = now_s;
      first_.reset();
      return false;
    }
    if (told_ || now_s - since_ < kFrom) return false;
    if (!first_) {
      first_ = look();
      looked_ = now_s;
      return false;
    }
    if (now_s - looked_ < kFor) return false;
    const auto then = std::move(*first_);
    first_ = look();
    looked_ = now_s;
    return told_ = same_and_stuck(then, *first_);
  }
  // Every stopped thread and the main one are where they were, the main one waiting: a long collection works or reads its pages back.
  static bool same_and_stuck(const std::vector<GuestPlace>& then, const std::vector<GuestPlace>& now) {
    bool stopped = false, main = false;
    for (const auto& a : now) {
      if (!a.main && !a.suspended) continue;
      if (a.main && (a.suspended || !a.waiting)) return false;
      bool was = false;
      for (const auto& b : then) was |= a == b;
      if (!was) return false;
      stopped |= a.suspended;
      main |= a.main;
    }
    return stopped && main;
  }

 private:
  std::uint64_t frames_ = 0;
  std::int64_t since_ = 0, looked_ = 0;
  std::optional<std::vector<GuestPlace>> first_;
  bool told_ = false;
};
}  // namespace encore
