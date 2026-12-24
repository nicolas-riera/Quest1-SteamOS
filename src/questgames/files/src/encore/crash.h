// What a crash says of itself, for the engine's own report (platform/posix/crash_report.cpp). All of it may run in a signal handler.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <fcntl.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "encore/trace.h"

namespace encore {
// What the engine is at with the two drivers; nullptr: nothing of its own. String literals only.
inline std::atomic<const char*> doing{nullptr};
struct Doing {
  explicit Doing(const char* what) : now(what), before(doing.exchange(what, std::memory_order_relaxed)) { Trace::get().add(now, true); }
  ~Doing() {
    Trace::get().add(now, false);
    doing.store(before, std::memory_order_relaxed);
  }
  Doing(const Doing&) = delete;
  const char* now;
  const char* before;
};

// "libGLESv2_adreno.so+0x1234" for an address in a mapped file, its offset in the file. The dynamic linker knows nothing of the libraries
// that libhybris loads, the drivers among them: a crash in one was "unknown+0x7f94a0a824" (headset, 2026-12-24).
inline bool mapped_at(std::uintptr_t address, char* out, std::size_t size) {
  const int fd = ::open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  char line[512];
  std::size_t length = 0;
  bool found = false, more = true;
  while (more && !found) {
    char block[1024];
    const auto n = ::read(fd, block, sizeof(block));
    more = n > 0;
    for (long i = 0; i < n && !found; ++i) {
      if (block[i] != '\n') {
        if (length < sizeof(line) - 1) line[length++] = block[i];
        continue;
      }
      line[length] = 0;
      length = 0;
      const char* p = line;
      const auto number = [&p] {
        std::uint64_t v = 0;
        for (;; ++p) {
          const int digit = *p >= '0' && *p <= '9' ? *p - '0' : *p >= 'a' && *p <= 'f' ? *p - 'a' + 10 : -1;
          if (digit < 0) return v;
          v = v << 4 | unsigned(digit);
        }
      };
      const auto begin = number();
      ++p;
      const auto end = number();
      if (address < begin || address >= end) continue;
      const char* path = std::strchr(p, '/');
      if (!path) break;
      if (*p) ++p;  // the space, then the permissions and a space
      p = std::strchr(p, ' ');
      if (!p) break;
      ++p;
      const auto offset = number();
      const char* name = std::strrchr(path, '/') + 1;
      std::snprintf(out, size, "%s+0x%llx", name, static_cast<unsigned long long>(address - begin + offset));
      found = true;
    }
  }
  ::close(fd);
  return found;
}
}  // namespace encore
