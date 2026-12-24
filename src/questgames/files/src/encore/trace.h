// The engine's half of a frame's timeline: its calls into SteamVR and what it does with the two drivers, each with its time and thread.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Only with ENCORE_TRACE=1. Then a new time on /tmp/quest1-apptrace (`touch`) starts two seconds of it, here as in our Vulkan layer when that
// is built with tools/headset-dev/app-trace.patch, on the same clock and in the same format: /tmp/quest1-apptrace-engine-PID.txt,
// read by tools/headset-dev/questgames/frames.py.
#pragma once

#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

namespace encore {
class Trace {
 public:
  static Trace& get() {
    static auto* t = new Trace;
    return *t;
  }
  void add(const char* what, bool begins) {
    if (!wanted_) return;
    const auto now = clock(CLOCK_MONOTONIC);
    if (now >= next_.load(std::memory_order_relaxed)) poll(now);
    if (!recording_.load(std::memory_order_acquire)) return;
    const auto i = count_.fetch_add(1, std::memory_order_relaxed);
    if (i < events_.size()) events_[i] = {now, what, int(::syscall(SYS_gettid)), begins};
  }

 private:
  struct Event {
    std::uint64_t ns = 0;
    const char* what = nullptr;
    int thread = 0;
    bool begins = false;
  };
  static std::uint64_t clock(clockid_t id) {
    timespec t{};
    ::clock_gettime(id, &t);
    return std::uint64_t(t.tv_sec) * 1'000'000'000 + std::uint64_t(t.tv_nsec);
  }
  void poll(std::uint64_t now) {
    const std::unique_lock one(lock_, std::try_to_lock);
    if (!one) return;
    next_ = now + 100'000'000;
    if (recording_) {
      if (now < until_) return;
      recording_ = false;
      write();
      return;
    }
    struct stat s {};
    if (::stat("/tmp/quest1-apptrace", &s)) return;
    const auto touched = std::uint64_t(s.st_mtim.tv_sec) * 1'000'000'000 + std::uint64_t(s.st_mtim.tv_nsec);
    if (touched == seen_ || clock(CLOCK_REALTIME) - touched > 2'000'000'000) return;
    seen_ = touched;
    events_.assign(20000, {});
    count_ = 0;
    until_ = now + 2'000'000'000;
    recording_.store(true, std::memory_order_release);
  }
  void write() const {
    const auto path = "/tmp/quest1-apptrace-engine-" + std::to_string(::getpid()) + ".txt";
    std::FILE* f = std::fopen(path.c_str(), "w");
    if (!f) return;
    for (std::size_t i = 0; i < events_.size() && i < count_; ++i) {
      const auto& e = events_[i];
      if (!e.what) continue;
      std::string what(e.what);
      for (char& c : what)
        if (c == ' ') c = '_';
      std::fprintf(f, "%llu %d engine %s%s 0 0 -\n", static_cast<unsigned long long>(e.ns), e.thread, e.begins ? "+" : "-", what.c_str());
    }
    std::fclose(f);
  }
  const bool wanted_ = std::getenv("ENCORE_TRACE") != nullptr;
  std::mutex lock_;
  std::atomic<bool> recording_{false};
  std::atomic<std::uint64_t> next_{0};
  std::atomic<std::size_t> count_{0};
  std::uint64_t until_ = 0, seen_ = 0;
  std::vector<Event> events_;
};
}  // namespace encore
