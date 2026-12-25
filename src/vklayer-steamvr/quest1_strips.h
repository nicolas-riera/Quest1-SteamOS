// quest1_strips: a big one-draw pass of vrcompositor's cut in strips, each a render pass of its own (quest1_rpmerge.c, rm_strips).
//
// The GPU takes a batch off for a higher ring's only between two render passes. vrcompositor makes the smaller levels of a panel's texture
// each time its picture changes, the first with one draw of 930x1024 pixels for SteamVR's settings, and a warp of Monado's that came while
// it ran began 1.9 to 4 ms late, too late for its vsync at 104 Hz (the trace of 2026-12-25, docs/performance.md): the settings scrolled over
// the room view missed one in ten of them. A render pass costs 0.05 ms with nothing in it, so no smaller strips than needed.
// No Vulkan in here: test_strips.c checks it on the PC (tests/test_native.py).
#pragma once

#include <stdint.h>

//! Of a strip, about 0.4 ms of the levels' shader
#define Q1_STRIP_PIXELS (128 * 1024)

//! In how many strips to cut a draw over w x h pixels; 1: not at all
static inline uint32_t q1_strips(uint32_t w, uint32_t h)
{
	const uint64_t px = (uint64_t)w * h;
	if (px < 2 * Q1_STRIP_PIXELS)
		return 1;
	const uint64_t n = (px + Q1_STRIP_PIXELS - 1) / Q1_STRIP_PIXELS;
	return n > h ? h : (uint32_t)n;
}

//! The first row of strip k of n over h rows (k = n: the end)
static inline uint32_t q1_strip_at(uint32_t k, uint32_t n, uint32_t h) { return (uint32_t)((uint64_t)h * k / n); }
