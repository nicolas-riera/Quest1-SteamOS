// even_pace.h: a player of the game's is told evenly that its sound was taken, as on a Quest, however the headset's sound system takes it.
//
// Horizon OS takes a few milliseconds of sound at a time. PipeWire takes 20 ms at once here (docs/audio.md: one period for the output and the echo
// canceller), so a game's buffers of 21.3 ms were given back every 20 ms, 1.3 ms earlier each time, and then once after 40. The mixer in Unity (FMOD)
// fills a buffer in the time that it lasts: every few buffers the engine read the end of one that was not filled yet, and up to 160 frames of the one before
// were heard again. Some 13 times a second in Gorilla Tag (2026-12-29): a crackle.
//
// So the writer sees what the device took become free at the rate at which it is heard, over the time until the device takes more.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace encore {

class EvenPace {
 public:
  // What the writer keeps beyond the buffer that the game asked for, in ms: the device may come for more a little early.
  static constexpr std::uint32_t kEarlyMs = 5;
  static constexpr std::uint32_t early(std::uint32_t rate) { return rate * kEarlyMs / 1000; }

  // The device's thread alone: it took `frames`. Several calls within kTogetherNs are one turn of the sound system's.
  void took(std::uint64_t now_ns, std::uint32_t frames) {
    if (!frames) return;
    if (now_ns - turn_ns_ > kTogetherNs) {
      turn_ns_ = now_ns;
      turn_frames_ = 0;
    }
    turn_frames_ = std::min(turn_frames_ + frames, kMost);
    turn_.store((now_ns / 1000) << kBits | turn_frames_, std::memory_order_release);
  }

  // The writer: how many of the frames that were taken it is not told of yet.
  std::uint32_t untold(std::uint64_t now_ns, std::uint32_t rate) const {
    const auto turn = turn_.load(std::memory_order_acquire);
    const std::uint64_t frames = turn & kMost, at_us = turn >> kBits, now_us = now_ns / 1000;
    if (!frames || now_us <= at_us) return std::uint32_t(frames);
    // 2 % faster than it is heard: all of it is told by the next turn
    const auto told = (now_us - at_us) * rate / 1000 * 102 / 100000;
    return std::uint32_t(told >= frames ? 0 : frames - told);
  }

 private:
  static constexpr std::uint64_t kTogetherNs = 4'000'000;
  static constexpr unsigned kBits = 16;
  static constexpr std::uint32_t kMost = (1u << kBits) - 1;
  std::uint64_t turn_ns_ = 0;
  std::uint32_t turn_frames_ = 0;
  std::atomic<std::uint64_t> turn_{0};  // when, in us, and how many frames
};

}  // namespace encore
