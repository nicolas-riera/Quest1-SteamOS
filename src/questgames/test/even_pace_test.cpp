// even_pace_test.cpp: a game's buffers of 1024 frames come back every 21.3 ms while the sound system takes 960 at once every 20 ms, and it is never
// short of sound (docs/quest-games.md, "The sound that crackled")
// SPDX-License-Identifier: GPL-3.0-or-later
#undef NDEBUG
#include "encore/even_pace.h"

#include <cassert>
#include <cstdio>

struct Seen { double least = 1e9, most = 0; long missing = 0; };

// One player as in the engine: a worker looks each ms and writes what there is room for, the device takes `calls` times 480 frames a turn
static Seen play(bool even, unsigned rate, unsigned device, unsigned buffer, unsigned calls, unsigned late_ms) {
  encore::EvenPace pace;
  Seen seen;
  const long want = long(device) * rate / 48000, room = long(want) * 2;
  long level = 0, in_buffer = 0;
  double back = 0;
  const auto turn_ms = device * calls / 48.0;
  double next = 5;
  unsigned n = 0;
  for (long us = 1000; us < 20'000'000; us += 1000) {
    const auto now = std::uint64_t(us) * 1000;
    if (us / 1000.0 >= next) {
      for (unsigned c = 0; c < calls; ++c) {
        const auto got = level < want ? level : want;
        if (us > 1'000'000) seen.missing += want - got;
        level -= got;
        pace.took(now + c * 50'000, unsigned(got));
      }
      next = 5 + ++n * turn_ms + (n % 7 == 3 ? late_ms : 0);  // (one turn in seven comes late, and the one after it that much earlier)
    }
    long limit = room - level;
    if (even) limit -= long(pace.untold(now + 200'000, rate)) - long(encore::EvenPace::early(rate));
    while (limit > 0) {
      const long write = limit < long(buffer) - in_buffer ? limit : long(buffer) - in_buffer;
      level += write; limit -= write; in_buffer += write;
      if (in_buffer < long(buffer)) break;
      in_buffer = 0;
      const auto at = us / 1000.0;
      if (us > 1'000'000) {
        const auto gap = at - back;
        seen.least = gap < seen.least ? gap : seen.least;
        seen.most = gap > seen.most ? gap : seen.most;
      }
      back = at;
      break;  // (the game's callback runs before the next buffer is looked at)
    }
  }
  return seen;
}

int main() {
  const auto was = play(false, 48000, 480, 1024, 2, 0), now = play(true, 48000, 480, 1024, 2, 0);
  std::printf("48 kHz, 960 at once: buffers back after %.0f to %.0f ms, now %.0f to %.0f\n", was.least, was.most, now.least, now.most);
  assert(was.least <= 20 && was.most >= 40);
  assert(now.least >= 20 && now.most <= 23 && !now.missing);
  // 44.1 kHz, small buffers, a sound system that takes 10 ms at a time, and turns that come late
  const auto other = play(true, 44100, 480, 1024, 2, 0), small = play(true, 48000, 480, 256, 2, 0), ten = play(true, 48000, 480, 1024, 1, 0);
  assert(other.least >= 21 && other.most <= 25 && !other.missing);
  assert(small.least >= 4 && small.most <= 7 && !small.missing);
  assert(ten.least >= 20 && ten.most <= 23 && !ten.missing);
  assert(!play(true, 48000, 480, 1024, 2, 4).missing);
  encore::EvenPace fresh;
  assert(fresh.untold(1'000'000, 48000) == 0);
  fresh.took(1'000'000'000, 960);
  assert(fresh.untold(1'000'000'000, 48000) == 960 && fresh.untold(1'010'000'000, 48000) < 490 && fresh.untold(1'020'000'000, 48000) == 0);
  return 0;
}
