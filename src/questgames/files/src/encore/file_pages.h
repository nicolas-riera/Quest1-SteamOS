// file_pages.h: a file that a game maps is the file's own pages, not a copy of it (patches/44-files-in-place.patch, docs/quest-games.md, "The files of a game").
//
// On Android a private mapping of a file costs nothing until it is read, and what was read can be dropped again. Venture read the whole of it into plain memory,
// which can only go to swap: Gorilla Tag had its libil2cpp.so there once as it maps it (109 MB), and once more as the linker loads it. A mapping stays private:
// a page that is written to is the game's from then on, as on Android.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <vector>

#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace encore {
inline constexpr std::uint64_t kPage = 4096;
// The smallest run that gets a mapping of its own: the kernel allows 65530 of them, and Steam's games had 5947 (2026-12-27)
inline constexpr std::uint64_t kPiece = 64 << 10;

// A plain reservation again: nothing of what was there may show in the next mapping of the range.
inline bool unplace(void* at, std::uint64_t size) {
  return mmap(at, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) != MAP_FAILED;
}
// The file's pages at `at`, readable: the bytes that they cover, up to the end of the file's last page (past it a read would be a SIGBUS: that part stays as
// it is). 0: not a file, or nothing of it there; the range is then as it was, or a reservation.
inline std::uint64_t place_file(void* at, std::uint64_t size, int fd, std::uint64_t offset) {
  struct stat s;
  if (fstat(fd, &s) || !S_ISREG(s.st_mode) || std::uint64_t(s.st_size) <= offset) return 0;
  size = std::min(size, (std::uint64_t(s.st_size) - offset + kPage - 1) & ~(kPage - 1));
  if (mmap(at, size, PROT_READ, MAP_PRIVATE | MAP_NORESERVE | MAP_FIXED, fd, off_t(offset)) != MAP_FAILED) return size;
  unplace(at, size);
  return 0;
}
// All of it, or false
inline bool read_file(int fd, std::uint64_t offset, void* out, std::uint64_t size) {
  auto* p = static_cast<char*>(out);
  while (size) {
    const auto n = pread(fd, p, size, off_t(offset));
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    p += n, offset += std::uint64_t(n), size -= std::uint64_t(n);
  }
  return true;
}
// Calls run(from, bytes) for each run of pieces of memory that are what the file has there: a library's code after its relocation.
template <class Run>
void same_runs(const void* memory, std::uint64_t size, int fd, std::uint64_t offset, Run&& run) {
  std::vector<char> bytes(kPiece);
  const auto* m = static_cast<const char*>(memory);
  std::uint64_t from = 0, at = 0;
  while (at < size) {
    const auto n = std::min(kPiece, size - at);
    const bool same = read_file(fd, offset + at, bytes.data(), n) && !std::memcmp(bytes.data(), m + at, n);
    if (!same && at > from) run(from, at - from);
    at += n;
    if (!same) from = at;
  }
  if (at > from) run(from, at - from);
}
}  // namespace encore
