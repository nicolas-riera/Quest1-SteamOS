// next_frame.h: SteamVR's wait for the next frame beside the game's work (patches/23-draw-while-waiting.patch, docs/quest-games.md).
//
// SteamVR lets a frame begin at one moment of each period only (5.9 ms after a vsync at 90 Hz), and only once the frame before was
// ended. A game that draws for longer than a period less that wait ended its frame just too late for the next such moment and stood
// still until the one after: 44.8 frames a second at 90 Hz, exactly half, with the CPU and the GPU half idle (Beat Saber, 2026-12-24).
// So the wait and the begin are made here as soon as a frame has ended, and the game goes on at once with the time that its next frame
// will have, a period later. It meets SteamVR's answer when it ends that frame: a game that is too fast waits there, and no more than
// one frame is ever under way.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace encore {
// How long a game draws, from its frame's begin to its end, and whether it goes on beside the wait. A quick one does not: it loses nothing
// by waiting, and has younger poses. Every other does, also one that draws for longer than a period or shares the GPU with the room view
// or the dashboard: in turn it falls to every second vsync and stays there. Beat Saber in a song at 72 Hz, in turn and beside the wait
// (2026-12-25): the room view 51 and 65 frames a second, with the spectator 50 and 59; the dashboard in use with the spectator 36 and
// 54 to 67; only SteamVR's settings are no better for it, 68 and 65 to 66, with the spectator 59 and 53 to 59.
class Drawing {
 public:
  void took(std::int64_t ns) {
    ns = ns < 0 ? 0 : ns > 100'000'000 ? 100'000'000 : ns;  // a hitch is no average
    average_ = average_ ? (average_ * 7 + ns) / 8 : ns;
  }
  bool goes_on(std::int64_t period) { return on_ = period > 0 && average_ * 100 > period * (on_ ? 35 : 45); }
  void restart() { *this = {}; }

 private:
  std::int64_t average_ = 0;
  bool on_ = false;
};

// Whether the game's wait must be answered without the host. `asked`: the host has been asked for a frame that no end has taken yet; that
// is the one drawn now when the game began it so (`begun_ahead`), else the one it waits for. The host's own wait may only follow its begin
// of the frame before (`answered`): with that still under way there is no going back to the plain order yet.
constexpr bool only_ahead(bool asked, bool begun_ahead, bool answered) { return asked && !(begun_ahead && answered); }

// One request at a time, on a thread of its own: Answer is what the host said of the next frame.
template <class Answer>
class NextFrame {
 public:
  ~NextFrame() {
    if (!shared_) return;
    std::lock_guard lock(shared_->mutex);
    shared_->retired = true;
    shared_->changed.notify_all();  // the thread may be in the host's wait: it ends by itself
  }
  bool asked() const {
    if (!shared_) return false;
    std::lock_guard lock(shared_->mutex);
    return shared_->state != State::idle;
  }
  // False with a request under way already.
  bool ask(std::function<Answer()> work) {
    if (!shared_) {
      shared_ = std::make_shared<Shared>();
      std::thread([shared = shared_] { shared->run(); }).detach();
    }
    std::lock_guard lock(shared_->mutex);
    if (shared_->state != State::idle) return false;
    shared_->work = std::move(work);
    shared_->cancelled = false;
    shared_->answer.reset();
    shared_->state = State::asked;
    shared_->changed.notify_all();
    return true;
  }
  // The answer if it is there already; it stays.
  std::optional<Answer> look() const {
    if (!shared_) return std::nullopt;
    std::lock_guard lock(shared_->mutex);
    return shared_->state == State::answered ? shared_->answer : std::nullopt;
  }
  // Waits for the answer and takes it. Nothing: none was asked for, or it was cancelled.
  std::optional<Answer> take() {
    if (!shared_) return std::nullopt;
    std::unique_lock lock(shared_->mutex);
    shared_->changed.wait(lock, [&] { return shared_->state != State::asked || shared_->cancelled; });
    if (shared_->state != State::answered || shared_->cancelled) return std::nullopt;
    shared_->state = State::idle;
    return std::exchange(shared_->answer, std::nullopt);
  }
  // Whoever waits in take() goes on without an answer; the host's own calls are not interrupted.
  void cancel() {
    if (!shared_) return;
    std::lock_guard lock(shared_->mutex);
    if (shared_->state == State::idle) return;
    shared_->cancelled = true;
    shared_->changed.notify_all();
  }
  // Cancelled, and the host's calls have returned.
  void drain() {
    if (!shared_) return;
    cancel();
    std::unique_lock lock(shared_->mutex);
    shared_->changed.wait(lock, [&] { return shared_->state != State::asked; });
    shared_->state = State::idle;
    shared_->answer.reset();
  }

 private:
  enum class State { idle, asked, answered };
  struct Shared {
    std::mutex mutex;
    std::condition_variable changed;
    State state = State::idle;
    bool cancelled = false, retired = false;
    std::function<Answer()> work;
    std::optional<Answer> answer;
    void run() {
      std::unique_lock lock(mutex);
      for (;;) {
        changed.wait(lock, [&] { return state == State::asked || retired; });
        if (retired) return;
        auto now = std::exchange(work, nullptr);
        lock.unlock();
        std::optional<Answer> got(now());
        now = nullptr;
        lock.lock();
        answer = std::move(got);
        state = State::answered;
        changed.notify_all();
      }
    }
  };
  std::shared_ptr<Shared> shared_;
};
}  // namespace encore
