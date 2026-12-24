// No window beside the headset: the headset is the only screen. Venture's mirror is replaced by this file.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "xr/desktop_mirror.h"

namespace venture::xr {
void mirror_axis(const XrFovf&, float& x, float& y) { x = y = 0.5f; }
bool mirror_ready() { return false; }
void mirror_capture(const XrGraphicsBindingVulkanKHR&, bool, const MirrorSource&) {}
}  // namespace venture::xr
