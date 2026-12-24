// frame_thread.h: a CPU for the thread that waits for the display's frames (patches/21-frame-threads.patch, docs/quest-games.md).
//
// A game's frame threads run SCHED_FIFO on CPUs 4 to 6, with SteamVR's, Monado's, the tracking's and the audio's: those were 86 % busy
// in a song of Beat Saber at 90 Hz, CPU 7 was at 33 %, and the game's main thread stood ready without a CPU for 5 to 14 % of the time
// (2026-12-24). q1-cpuset keeps realtime threads off CPU 7, the Wi-Fi's, but leaves one that has no other: 0.2 % there.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <pthread.h>
#include <sched.h>

#include <atomic>

namespace encore {
constexpr int kFrameCpu = 7;
// What a thread may use when nobody restricted it, once `taken`. A thread is born with the CPUs of the one that starts it: those that
// the frame thread starts get all of them back, the engine's by the attributes new threads have by default, the game's by any_cpu().
struct FrameCpu {
  cpu_set_t all;
  std::atomic<bool> taken{false};
};
inline FrameCpu frame_cpu;

// Gives the calling thread CPU 7 for itself. Only one has it, the first to ask.
inline bool take_frame_cpu(int cpu = kFrameCpu) {
  static std::atomic<bool> asked{false};
  cpu_set_t all, one;
  CPU_ZERO(&one);
  CPU_SET(cpu, &one);
  if (sched_getaffinity(0, sizeof(all), &all) || CPU_COUNT(&all) < 2 || asked.exchange(true)) return false;
  if (sched_setaffinity(0, sizeof(one), &one)) {
    asked = false;
    return false;
  }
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
