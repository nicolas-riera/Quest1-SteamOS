// quest1_gpu_ring: which of kgsl's four rings the layer puts a process on (quest1_compat_device.c). A ring's batches are taken off the GPU
// for a higher ring's; on the same ring they wait for one another. From the top (2026-12-24, docs/performance.md): Monado's warp,
// vrcompositor, everything else with Steam's browser process in it, Steam's and SteamVR's pages.
// No Vulkan in here: test_gpu_ring.c checks it on the PC (tests/test_native.py).
#pragma once

#include <stdbool.h>
#include <string.h>

//! Whether the process @p prog (its short name) gets the low global priority. Steam's and SteamVR's web helpers draw
//! their pages in GPU batches of up to ~40 ms, Chromium's GPU process ("chrome") WebGL pages in 7 ms batches 40 times
//! a second (2026-12-21): on vrcompositor's ring it waits behind them and misses its frames. @p steam_browser: Steam's
//! browser process, whose uploads keep the default priority (2026-12-15).
static inline bool
q1_low_ring_process(const char *prog, bool steam_browser)
{
	if (!prog || steam_browser)
		return false;
	return !strcmp(prog, "steamwebhelper") || !strcmp(prog, "vrwebhelper") || !strcmp(prog, "chrome");
}

//! Whether @p prog gets the high one: vrcompositor. At the default priority it waited behind each page that Steam's browser process copies
//! for it, 3.4 ms of GPU in the median, 7.7 at most, and at 104 Hz its frames missed Monado's tick.
static inline bool
q1_high_ring_process(const char *prog)
{
	return prog && !strcmp(prog, "vrcompositor");
}

//! How many submissions the process @p prog may have waiting or on the GPU, 0: as many as it likes. SteamVR's pages are drawn 72 times a
//! second whether the GPU gets to them or not: vkQueueSubmit gives the work to a thread and returns, so nothing told them, and beside a
//! game that took the GPU they were 370 pictures, five seconds, behind, each still drawn (2026-12-24, docs/quest-games.md). With three
//! they are drawn as often as the GPU can.
static inline int
q1_submits_ahead(const char *prog)
{
	return prog && !strcmp(prog, "vrwebhelper") ? 3 : 0;
}
