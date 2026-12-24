// A program started while one of these lives finds its libraries at the top of memory, each time.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The engine lets the kernel trap system calls by where they are made from: the addresses that a game's code may have, 0x5580000000 to
// 0x7f80000000 on the headset (cpu/native_a64_backend.cpp). A program that the engine starts inherits that filter and cannot take it
// off. Its C library lies wherever the kernel's random layout puts it, 1 GB more or less below 0x7fb8000000, so one start in some
// had it inside, and its first system call was its last: "verifier process failed, exit 159", SIGSYS (headset, 2026-12-24; the
// run after it passed). Without the random part it is always above.
#pragma once

#include <sys/personality.h>

namespace encore {
class FixedAddresses {
 public:
  FixedAddresses() : before_(::personality(0xffffffff)) {
    if (before_ != -1) ::personality(static_cast<unsigned long>(before_) | ADDR_NO_RANDOMIZE);
  }
  // this thread's again: a program under way keeps what it got
  ~FixedAddresses() {
    if (before_ != -1) ::personality(static_cast<unsigned long>(before_));
  }
  FixedAddresses(const FixedAddresses&) = delete;

 private:
  int before_;
};
}  // namespace encore
