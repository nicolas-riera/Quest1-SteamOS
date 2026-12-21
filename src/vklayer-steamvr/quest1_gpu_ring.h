// quest1_gpu_ring: which processes the layer puts on kgsl's low ring, below vrcompositor's (quest1_compat_device.c).
// No Vulkan in here: test_gpu_ring.c checks it on the PC (tests/test_native.py).
#pragma once

#include <stdbool.h>
#include <string.h>

//! Whether the process @p prog (its short name) gets the low global priority. Steam's and SteamVR's web helpers draw
//! their pages in GPU batches of up to ~40 ms, Chromium's GPU process ("chrome") WebGL pages in 7 ms batches 40 times
//! a second (2026-12-21): on vrcompositor's ring it waits behind them and misses its frames. @p steam_browser: Steam's
//! browser process, whose small uploads stay next to vrcompositor (2026-12-15).
static inline bool
q1_low_ring_process(const char *prog, bool steam_browser)
{
	if (!prog || steam_browser)
		return false;
	return !strcmp(prog, "steamwebhelper") || !strcmp(prog, "vrwebhelper") || !strcmp(prog, "chrome");
}
