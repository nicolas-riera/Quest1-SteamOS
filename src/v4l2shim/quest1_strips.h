// quest1_strips.h: a big copy of pixels made as several, so that the GPU can be taken over between two (quest1_angle_egl.c).
//
// Steam's browser copies each frame of its page into the texture it shares with SteamVR with one glBlitFramebuffer, 1920x1080. The GPU gives
// way to another program between two batches, not within a draw: Monado's warp, which has 6 ms for its picture at 104 Hz, waited 1.4 ms for
// that copy to end, up to 2.8, three times a second, and the panels showed the last picture once more (2026-12-24, docs/performance.md).
#pragma once

#include <stdbool.h>

#define Q1_STRIPS 6
#define Q1_STRIP_ALIGN 16 //!< rows: whole blocks of the texture's compression

//! The i-th strip (< Q1_STRIPS) of a copy of rows s0..s1 to d0..d1, of as many rows each, maybe upside down. False: there is none, or
//! the copy is not one to cut (i 0: it is to be made as it is).
static inline bool q1_strip(int s0, int s1, int d0, int d1, int i, int *a0, int *a1, int *b0, int *b1)
{
	const int n = d1 > d0 ? d1 - d0 : d0 - d1, m = s1 > s0 ? s1 - s0 : s0 - s1, dir = d1 > d0 ? 1 : -1, sdir = s1 > s0 ? 1 : -1;
	if (n != m || n < 2 * Q1_STRIPS * Q1_STRIP_ALIGN)
		return false;
	const int step = ((n + Q1_STRIPS - 1) / Q1_STRIPS + Q1_STRIP_ALIGN - 1) / Q1_STRIP_ALIGN * Q1_STRIP_ALIGN, at = i * step;
	if (at >= n)
		return false;
	const int end = at + step < n ? at + step : n;
	*a0 = s0 + sdir * at, *a1 = s0 + sdir * end;
	*b0 = d0 + dir * at, *b1 = d0 + dir * end;
	return true;
}
