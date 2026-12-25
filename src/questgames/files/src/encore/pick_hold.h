// pick_hold.h: a game's picture is handed to SteamVR beside the moment at which vrcompositor takes one, never just at it (app_pick.h has why and
// how; patches/32-beside-the-pick.patch, docs/quest-games.md "Handed over beside the pick").
//
// It also watches that the time a game is told for a frame is the one its picture is really shown at. The game's movement is worked out for that
// time, and the hands are put where they will be then: a whole period wrong, and everything near trembles as the head turns with it.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <time.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>

#include "encore/app_pick.h"

namespace encore {
// How far the display times that a game is told are from the real ones: a correction of whole periods, once the mean of 72 frames in a row is more
// than 0.6 of one off, two at most. Less than that is the panels' own rate against the game's, or the picture's place in the period: not a mistake.
class ToldTime {
 public:
  // What to add to SteamVR's own prediction.
  std::int64_t shift() const { return shift_; }
  // A frame was told `told` (with the shift) and is shown at `real`.
  void shown(std::int64_t told, std::int64_t real, std::int64_t period) {
    sum_ += told - real;
    if (++n_ < 72) return;
    error_ = sum_ / n_;
    sum_ = n_ = 0;
    const auto off = error_ < 0 ? -error_ : error_;
    if (period <= 0 || off * 10 < period * 6) return;
    const auto periods = std::max<std::int64_t>(1, (off + period / 2) / period);
    shift_ = std::clamp(shift_ - (error_ < 0 ? -periods : periods) * period, -2 * period, 2 * period);
  }
  void restart() { *this = {}; }
  std::int64_t error() const { return error_; }  // the last mean, told - shown

 private:
  std::int64_t shift_ = 0, sum_ = 0, n_ = 0, error_ = 0;
};

// The render thread's own.
class PickHold {
 public:
  explicit PickHold(const char* path = Q1_PICK_FILE) : path_(path) {}
  // Waits until a picture that is ready now may go. When the page says nothing, at once.
  void wait() {
    const auto now = clock();
    const auto ns = hold(now);
    if (ns <= 0) return;
    const auto until = now + ns;
    const timespec at{time_t(until / 1'000'000'000), long(until % 1'000'000'000)};
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &at, nullptr) == EINTR) {
    }
  }
  // How long that is, at `now`; counted.
  std::int64_t hold(std::int64_t now) {
    if (!page_ && now - tried_ > 1'000'000'000) {
      tried_ = now;
      page_ = q1_pick_map(path_, false);  // (made by vrcompositor's layer at an app's first picture)
    }
    ++frames_;
    known_ = q1_pick_read(page_, now, &pick_);
    handed_ = now;
    if (!known_) return 0;
    ++seen_;
    const auto ns = q1_pick_hold(&pick_, now);
    held_ += ns > 0;
    sum_ += ns;
    handed_ = now + ns;
    return ns;
  }
  // When the panels show the picture that wait() just let go, 0: not known.
  std::int64_t display() const { return known_ ? q1_pick_display(&pick_, handed_) : 0; }
  std::int64_t period() const { return known_ ? pick_.period_ns : 0; }
  struct Said {
    unsigned frames, known, held;
    double mean_ms;
  };
  Said said() {
    const Said s{frames_, seen_, held_, held_ ? double(sum_) / held_ / 1e6 : 0};
    frames_ = seen_ = held_ = 0;
    sum_ = 0;
    return s;
  }

 private:
  static std::int64_t clock() {
    timespec t{};
    ::clock_gettime(CLOCK_MONOTONIC, &t);
    return std::int64_t(t.tv_sec) * 1'000'000'000 + t.tv_nsec;
  }
  const char* path_;
  const q1_app_pick* page_ = nullptr;
  q1_app_pick pick_{};
  std::int64_t tried_ = -2'000'000'000, handed_ = 0, sum_ = 0;
  unsigned frames_ = 0, seen_ = 0, held_ = 0;
  bool known_ = false;
};
}  // namespace encore
