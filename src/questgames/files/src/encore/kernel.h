// The kernel this runs on: asked first by encore-cli and by encore-engine, before anything else of theirs.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <sys/utsname.h>

#include "encore/rules.h"

namespace encore {
inline constexpr char kOtherKernel[] = "Encore runs on Quest1-SteamOS only (kernel monterey-proteus)";
inline bool on_our_kernel() {
  utsname u{};
  return !uname(&u) && our_kernel(u.release);
}
}  // namespace encore
