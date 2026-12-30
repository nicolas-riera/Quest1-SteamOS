// The routines of guest_a64.S given to a 64-bit game (docs/quest-games.md, "What a game asks of the C library").
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace venture {
class HleLibrary;
class GuestThread;
}  // namespace venture
namespace venture::hle::libc::guest64 {
// After the engine's own functions of that library: those that are here take their place.
void give_libc(HleLibrary& lib);
void give_libm(HleLibrary& lib);
// The word that the routines read behind pthread_self(): once the thread has its number (core/thread.cpp)
void thread_words(GuestThread& thread);
}  // namespace venture::hle::libc::guest64
