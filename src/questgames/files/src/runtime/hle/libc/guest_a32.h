// The routines of guest_a32.S given to a 32-bit game that runs on the CPU itself (cpu/native_a32.h, docs/quest-games.md, "32-bit games").
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace venture {
class HleLibrary;
class GuestThread;
}  // namespace venture
namespace venture::hle::libc::guest32 {
// Before any library: the calls that Venture has for 64-bit games only (more_a32.cpp)
void more_calls();
// After the engine's own functions of that library: those that are here take their place.
void give_libc(HleLibrary& lib);
void give_libm(HleLibrary& lib);
// The words that the routines read behind pthread_self(): once the thread has its number (core/thread.cpp)
void thread_words(GuestThread& thread);
// A pthread key was made or deleted: its count, odd while it is one (threads.cpp)
void key_changed(unsigned key, std::uint64_t count);
}  // namespace venture::hle::libc::guest32
