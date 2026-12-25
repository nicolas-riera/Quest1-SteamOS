// eye_size.h: when what was learned of a game's eye size is written down (patches/25-eye-size-of-a-start.patch, docs/quest-games.md).
//
// A game renders some multiple of the size it is told, and the engine tells it that much less from the next start on. A game may show its
// start in a smaller picture than itself: Beat Saber does, for 15 s. One ended in these lost the multiple it was known by (1.206 became
// 1.003), was told the whole size the next time, and asked for 1472x1616 instead of 1216x1344. SteamVR had no memory for that, and the
// game no picture any more (2026-12-24). So less than what is known holds only once nothing larger has come for a while, and that in
// three starts one after the other: its start can also be left standing, with a warning to be read and nobody to press on (2026-12-25).
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace encore {
class EyeSize {
 public:
  using Write = std::function<void()>;
  explicit EyeSize(std::chrono::milliseconds patience = std::chrono::seconds(90)) : patience_(patience) {}
  static constexpr int kStarts = 3;
  // `known`: the multiple this start began with; `less`: the starts before it, in a row, that stayed under it. `write` puts the multiple
  // down, `count` that one start more did. Either may run later, on another thread.
  void learned(double multiple, std::optional<double> known, int less, Write write, std::function<void(int)> count) {
    std::lock_guard lock(shared_->mutex);
    const auto turn = ++shared_->turn;
    if (!known || multiple >= *known * 0.99) return write();
    std::thread([shared = shared_, patience = patience_, turn, less, write = std::move(write), count = std::move(count)] {
      std::this_thread::sleep_for(patience);
      std::lock_guard lock(shared->mutex);
      if (shared->turn != turn) return;
      less + 1 >= kStarts ? write() : count(less + 1);
    }).detach();
  }

 private:
  struct Shared {
    std::mutex mutex;
    unsigned turn = 0;
  };
  std::shared_ptr<Shared> shared_ = std::make_shared<Shared>();
  std::chrono::milliseconds patience_;
};
}  // namespace encore
