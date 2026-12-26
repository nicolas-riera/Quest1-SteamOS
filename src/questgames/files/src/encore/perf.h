// perf.h: how a game's pictures came, counted for its performance report (docs/game-reports.md). encore-cli makes the file in
// /dev/shm (memory, not the flash), the engine maps it and counts each picture: no thread, no file written while the game runs,
// and what was counted is still there after a game that crashed. One thread writes (the game's frames); encore-cli reads when
// the engine has ended.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace encore {
struct Perf {
  static constexpr std::uint32_t kMagic = 0x66726570, kVersion = 1;
  static constexpr std::uint64_t kLoading = 10'000'000'000ull;  // ns: the first pictures are the game's loading
  static constexpr std::uint64_t kFineStep = 250'000, kFineEnd = 50'000'000;     // ns: 200 buckets
  static constexpr std::uint64_t kCoarseStep = 2'000'000, kCoarseEnd = 250'000'000;  // 100 buckets
  std::uint32_t magic = kMagic, version = kVersion;
  std::uint64_t first_ns = 0, last_ns = 0;
  std::uint64_t frames = 0, late = 0, sum_ns = 0, longest_ns = 0, over_ns = 0;
  std::uint64_t covered_ns = 0;  // the dashboard over the game
  std::uint32_t fine[kFineEnd / kFineStep] = {};
  std::uint32_t coarse[(kCoarseEnd - kFineEnd) / kCoarseStep] = {};
  std::uint32_t over = 0;
  // the settings the engine knows; 0: not known
  std::uint32_t panel_hz = 0, eye_width = 0, eye_height = 0;
  std::uint8_t input = 0;  // 1 controllers, 2 hands
  bool broken = false;     // the next picture follows nothing: after the dashboard or a pause

  // A picture of the game's was taken. `now`: a monotonic clock; `period`: the panels', 0 if not known; `covered`: the
  // dashboard is over the game.
  void frame(std::uint64_t now, std::uint64_t period, bool covered) {
    if (!first_ns) {
      first_ns = last_ns = now;
      return;
    }
    const std::uint64_t gap = now > last_ns ? now - last_ns : 0;
    last_ns = now;
    if (period) panel_hz = std::uint32_t((1'000'000'000ull + period / 2) / period);
    if (covered) {
      covered_ns += gap;
      broken = true;
      return;
    }
    if (broken) {
      broken = false;
      return;
    }
    if (now - first_ns < kLoading) return;
    ++frames;
    sum_ns += gap;
    if (gap > longest_ns) longest_ns = gap;
    if (period && gap * 2 > period * 3) ++late;
    if (gap < kFineEnd) {
      ++fine[gap / kFineStep];
    } else if (gap < kCoarseEnd) {
      ++coarse[(gap - kFineEnd) / kCoarseStep];
    } else {
      ++over;
      over_ns += gap;
    }
  }
  // The session stopped showing pictures (the headset was taken off): the time until the next one is no stall.
  void pause() { broken = true; }
};

inline bool perf_is(const Perf& p) { return p.magic == Perf::kMagic && p.version == Perf::kVersion; }

// encore-cli: a new file of zeros with a Perf in it; false if it cannot be made.
inline bool perf_create(const std::string& file) {
  unlink(file.c_str());
  const int fd = open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (fd < 0) return false;
  const Perf empty;
  const bool ok = write(fd, &empty, sizeof(empty)) == ssize_t(sizeof(empty));
  close(fd);
  return ok;
}

// The engine: the counters of the file that ENCORE_PERF names, or nullptr (no reports: nothing is counted).
inline Perf* perf_map(const char* file = std::getenv("ENCORE_PERF")) {
  if (!file || !*file) return nullptr;
  const int fd = open(file, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) return nullptr;
  struct stat st{};
  void* at = fstat(fd, &st) == 0 && st.st_size == off_t(sizeof(Perf))
                 ? mmap(nullptr, sizeof(Perf), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)
                 : MAP_FAILED;
  close(fd);
  if (at == MAP_FAILED) return nullptr;
  auto* p = static_cast<Perf*>(at);
  return perf_is(*p) ? p : nullptr;
}

// The counters of this process's session, mapped on the first call. Without ENCORE_PERF every call is one test of nullptr.
inline Perf* perf_here() {
  static Perf* const p = perf_map();
  return p;
}

// encore-cli, when the engine has ended: the counters, and the file goes.
inline bool perf_take(const std::string& file, Perf& out) {
  const int fd = open(file.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) return false;
  const bool ok = read(fd, &out, sizeof(out)) == ssize_t(sizeof(out)) && perf_is(out);
  close(fd);
  unlink(file.c_str());
  return ok;
}
}  // namespace encore
