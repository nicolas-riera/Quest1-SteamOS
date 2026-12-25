// The end of a game that is asked to end: by Encore or Steam (SIGTERM), or by SteamVR, whose "Quit" is a session that goes to STOPPING.
// On Horizon OS a removed task is paused, stopped and killed; nothing waits for it.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>

namespace encore {
// Without a write, a change of the game's files or a running thread for this long, a game that was paused and stopped is done.
// Venture waits for a whole second, twice: 2 of the 3.2 s that a game took to end (headset, 2026-12-24).
inline constexpr std::chrono::milliseconds kQuiet{250};
// The same after what it had in its buffers was written: only the notice of that write is waited for
inline constexpr std::chrono::milliseconds kWritten{100};
// A game that is not done by then is ended as it stands, when no file is being written
inline constexpr std::chrono::milliseconds kQuitBound{1800};
// and even then: SteamVR kills an app 5 s after it asked
inline constexpr std::chrono::milliseconds kQuitLimit{4000};
// encore-cli kills an engine that is still there this long after it was asked
inline constexpr std::chrono::milliseconds kKillAfter{6000};

constexpr bool ends_as_it_stands(std::chrono::nanoseconds since_asked, bool writing, std::chrono::nanoseconds since_write, bool files_quiet) {
  if (since_asked < kQuitBound) return false;
  return since_asked >= kQuitLimit || (!writing && since_write >= kQuiet && files_quiet);
}

// SteamVR's events, given to the game one by one as it asks. A game that does not ask (it loads, or the headset lies on the table) would
// not hear that it is to end, and SteamVR kills it 5 s later (2026-12-25): then the engine looks itself and keeps what it finds
// for the game. `poll` fills an event and says whether there was one; `seen` is told of each, once.
template <class Event>
class HostEvents {
 public:
  static constexpr std::int64_t kIdle = 300'000'000;  // ns

  template <class Result, class Poll, class Seen>
  Result next(std::int64_t now, Event& out, Result there, Poll&& poll, Seen&& seen) {
    std::lock_guard lock(mutex_);
    asked_ = now;
    if (!kept_.empty()) {
      out = kept_.front();
      kept_.pop_front();
      return there;
    }
    const Result result = poll(out);
    if (result == there) seen(out);
    return result;
  }

  // The engine's own look, now and then. Never waits for a game that is asking.
  template <class Result, class Poll, class Seen>
  void look(std::int64_t now, const Event& empty, Result there, Poll&& poll, Seen&& seen) {
    std::unique_lock lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock() || now - asked_ < kIdle) return;
    for (int i = 0; i < 64 && kept_.size() < 256; ++i) {
      Event event = empty;
      if (poll(event) != there) return;
      seen(event);
      kept_.push_back(event);
    }
  }

 private:
  std::mutex mutex_;
  std::deque<Event> kept_;
  std::int64_t asked_ = 0;
};
}  // namespace encore
