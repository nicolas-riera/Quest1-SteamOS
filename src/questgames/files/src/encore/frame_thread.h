// frame_thread.h: a CPU each for the thread that waits for the display's frames and for the one that ends them (patches/21-frame-threads.patch,
// docs/quest-games.md).
//
// A game's frame threads run SCHED_FIFO on CPUs 4 to 6, with SteamVR's, Monado's, the tracking's and the audio's: those were 86 % busy
// in a song of Beat Saber at 90 Hz, CPU 7 was at 33 %, and the game's main thread stood ready without a CPU for 5 to 14 % of the time
// (2026-12-24). q1-cpuset keeps realtime threads off CPU 7, the Wi-Fi's, but leaves one that has no other: 0.2 % there.
//
// The render thread still waited 16 % of the time, pushed off 3000 times a second by threads that run for some microseconds: the kernel wakes each where
// it ran last, though another CPU is idle. It has CPU 6 now, and q1-cpuset keeps the others' realtime threads off it for as long as a game's thread
// is there (2026-12-26). A thread that does both has CPU 7 alone.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <pthread.h>
#include <sched.h>

#include <atomic>

namespace encore {
constexpr int kFrameCpu = 7, kDrawCpu = 6;
// What a thread may use when nobody restricted it, once `taken`. A thread is born with the CPUs of the one that starts it: those that
// the frame thread starts get all of them back, the engine's by the attributes new threads have by default, the game's by any_cpu().
struct FrameCpu {
  cpu_set_t all;
  std::atomic<bool> taken{false};
};
inline FrameCpu frame_cpu;

// Gives the calling thread that CPU for itself. Only one has it, the first to ask.
inline bool take_frame_cpu(int cpu = kFrameCpu) {
  static std::atomic<bool> taken[CPU_SETSIZE];
  auto& asked = taken[cpu];
  cpu_set_t all, one;
  CPU_ZERO(&one);
  CPU_SET(cpu, &one);
  if (sched_getaffinity(0, sizeof(all), &all) || CPU_COUNT(&all) < 2 || asked.exchange(true)) return false;
  if (sched_setaffinity(0, sizeof(one), &one)) {
    asked = false;
    return false;
  }
  static std::atomic<bool> known{false};
  if (known.exchange(true)) return true;  // (the second one: what new threads may use is known from the first)
  frame_cpu.all = all;
  pthread_attr_t fresh;
  if (!pthread_getattr_default_np(&fresh)) {
    if (!pthread_attr_setaffinity_np(&fresh, sizeof(all), &all)) pthread_setattr_default_np(&fresh);
    pthread_attr_destroy(&fresh);
  }
  frame_cpu.taken = true;
  return true;
}

// Called by each thread of the game as it starts.
inline void any_cpu() {
  if (frame_cpu.taken) sched_setaffinity(0, sizeof(frame_cpu.all), &frame_cpu.all);
}
}  // namespace encore
