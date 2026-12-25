// quest1_gpu_ring: which of kgsl's four rings the layer puts a process on (quest1_compat_device.c). A ring's batches are taken off the GPU
// for a higher ring's; on the same ring they wait for one another. From the top (2026-12-24, docs/performance.md): Monado's warp,
// vrcompositor with the cameras' picture and a 2D stream's, everything else with Steam's browser process in it, Steam's and SteamVR's pages.
// Every time a batch is taken off costs it 0.5 ms more (the same batch, stopped 0, 1 and 2 times: 1.15, 1.62, 2.12 ms; 2026-12-25).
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
//! for it, 3.4 ms of GPU in the median, 7.7 at most, and at 104 Hz its frames missed Monado's tick. And the cameras' picture for the room
//! view (src/camtap): a ring lower, over a stream at 104 Hz, the warp and vrcompositor took each of its 2.5 ms batches off the GPU 5 to 9
//! times: 11 pictures a second of the cameras' 30, 5 to 7 with the dashboard open and a spectator, "2 fps" to who wore it (2026-12-25).
//! And Steam's 2D stream (issue #184): its client draws a picture, copies it for vrcompositor and waits for the GPU at each step, one picture after
//! the other. Under vrcompositor's ring at 90 Hz that took 54 ms a picture, so 17 of the PC's 60 a second were shown (2026-12-25; docs/streaming.md).
static inline bool
q1_high_ring_process(const char *prog)
{
	return prog && (!strcmp(prog, "vrcompositor") || !strcmp(prog, "q1-ptprovider") || !strcmp(prog, "streaming_client"));
}
