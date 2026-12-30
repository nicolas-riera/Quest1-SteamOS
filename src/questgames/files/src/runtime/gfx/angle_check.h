// Encore: whether ANGLE carries a game here, for `encore-engine --gles-check` when the headset's own driver is not used (issue #263).
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>

namespace venture::gfx {
// Starts ANGLE on SteamVR's device as a game's first call does, and draws. What went wrong, or nothing.
std::string check_angle();
}  // namespace venture::gfx
