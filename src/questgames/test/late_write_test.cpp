// late_write_test.cpp: a game that writes into memory it has given back goes on, as on the headset's own system, whose malloc (jemalloc) keeps nothing in
// such a block (docs/quest-games.md, "Written after it was freed"). With "time": what a malloc and a free cost.
// tests/test_encore_late_writes.py builds it with mimalloc's source and mimalloc.patch where the source is
// SPDX-License-Identifier: GPL-3.0-or-later
#include <mimalloc.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <thread>
#include <vector>

static std::atomic<int> found{0};

// Blocks of `size`, every seventh given back and then written to (`bytes` of `what`), and as many taken again: none may be handed out twice.
static bool goes_on(std::size_t size, const void* what, std::size_t bytes, bool other_thread) {
  std::vector<unsigned char*> kept, given;
  for (int i = 0; i < 4000; ++i) (i % 7 ? kept : given).push_back(static_cast<unsigned char*>(mi_malloc(size)));
  for (auto* p : kept) std::memset(p, 0x5a, size);
  const auto give = [&] { for (auto* p : given) mi_free(p); };
  if (other_thread) std::thread(give).join();
  else give();
  for (std::size_t i = 0; i < given.size(); i += 5) std::memcpy(given[i], what, bytes);
  std::vector<unsigned char*> again;
  for (int i = 0; i < 20000; ++i) {
    again.push_back(static_cast<unsigned char*>(mi_malloc(size)));
    std::memset(again.back(), 0x33, size);
  }
  for (auto* p : kept)
    for (std::size_t i = 0; i < size; ++i)
      if (p[i] != 0x5a) return false;
  for (auto* p : again) mi_free(p);
  for (auto* p : kept) mi_free(p);
  return true;
}

// what it writes: numbers, zeros, a pointer of its own
static const void* cases_word(int i) {
  static std::uint64_t words[3] = {0x200000004, 0, reinterpret_cast<std::uint64_t>(&found)};
  return &words[i / 3 % 3];
}

int main(int argc, char** argv) {
  mi_register_error([](int, void*) { ++found; }, nullptr);
  if (argc > 1 && !std::strcmp(argv[1], "time")) {
    for (const std::size_t size : {16, 64, 400}) {
      std::vector<void*> ring(4096, nullptr);
      double best = 1e9;
      for (int round = 0; round < 7; ++round) {
        std::uint32_t at = 1;
        const auto began = std::chrono::steady_clock::now();
        for (int i = 0; i < 3'000'000; ++i) {
          at = at * 1664525 + 1013904223;
          auto& slot = ring[at >> 20];
          mi_free(slot);
          slot = mi_malloc(size);
        }
        best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - began).count() / 3e6);
      }
      for (void* p : ring) mi_free(p);
      std::printf("%zu bytes: %.1f ns for a free and a malloc\n", size, best);
    }
    return 0;
  }
  const std::uint32_t seen[] = {4, 2};  // what First Contact's block held (issue #295)
  const std::uint64_t one = 1, zero = 0;
  const std::uint64_t text = 0x6f6c6c6568;
  for (const std::size_t size : {16, 48, 400})
    for (const bool other : {false, true}) {
      struct { const char* name; const void* what; std::size_t bytes; } cases[] = {
          {"4 and 2", seen, 8}, {"a byte", &one, 1}, {"a word of zeros", &zero, 4}, {"zeros", &zero, 8}, {"text", &text, 8}};
      for (const auto& c : cases) {
        std::printf("%zu bytes, %s, freed by %s: ", size, c.name, other ? "another thread" : "its own");
        std::fflush(stdout);
        if (!goes_on(size, c.what, c.bytes, other)) return std::puts("another block was written over"), 1;
        std::puts("goes on");
      }
    }
  std::printf("all go on, %d entries found\n", found.load());
  // memory asked for as zeros is all zeros, the smallest too
  for (int i = 0; i < 50000; ++i) {
    const std::size_t size = 1 + i % 40;
    auto* const p = static_cast<unsigned char*>(i % 2 ? mi_calloc_aligned(1, size, 16) : mi_calloc(1, size));
    for (std::size_t at = 0; at < size; ++at)
      if (p[at]) return std::puts("not zeros"), 1;
    std::memset(p, 0xff, size);
    if (i % 3) mi_free(p);
  }
  // and nothing is lost by it: a game that does it all the time does not fill the memory
  std::set<std::uintptr_t> pages;
  for (int i = 0; i < 200000; ++i) {
    void* const some[] = {mi_malloc(48), mi_malloc(48), mi_malloc(48)};
    for (void* p : some) mi_free(p), pages.insert(reinterpret_cast<std::uintptr_t>(p) >> 16);
    std::memcpy(some[i % 3], cases_word(i), 8);
  }
  std::printf("%zu pages for 200000 of them\n", pages.size());
  if (pages.size() > 8) return 1;
}
