// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief Which cells of the warp's grid show nothing of the frame, only the picture under it (comp_window_mdp_warp.c).
 *
 * vrcompositor's layer says which parts of the frame's buffer something was drawn into (q1d_stream_half's cover). A cell beside all of
 * them is drawn with the picture alone: both read there cost 4.8 ms of GPU a frame, the picture alone 2.3 (2026-12-24).
 *
 * No Monado in here: test_warp_cover.c checks it on the PC (tests/test_native.py).
 */
#pragma once

#include "quest1_direct_proto.h"

#include <stdbool.h>
#include <stdint.h>

static inline float
q1_least(float a, float b, float c)
{
	const float m = a < b ? a : b;
	return m < c ? m : c;
}

//! Of a vertex, whose three channels lie at uv (u, v each) in the frame's buffer: four bits a part, set when all three are left of it,
//! right of it, above, below. A cell whose corners share one bit of a part has nothing of that part: its texture coordinates are
//! interpolated between theirs.
static inline uint32_t
q1_cover_mask(const float uv[6], const float cover[Q1D_COVERS][4], uint32_t ncover)
{
	// (the channels' extremes first: a pass over 1681 vertices for each warp)
	const float u0 = q1_least(uv[0], uv[2], uv[4]), u1 = -q1_least(-uv[0], -uv[2], -uv[4]);
	const float v0 = q1_least(uv[1], uv[3], uv[5]), v1 = -q1_least(-uv[1], -uv[3], -uv[5]);
	uint32_t m = 0;
	for (uint32_t c = 0; c < ncover && c < Q1D_COVERS; c++) {
		const float *r = cover[c];
		m |= (uint32_t)((u1 <= r[0]) | (u0 >= r[2]) << 1 | (v1 <= r[1]) << 2 | (v0 >= r[3]) << 3) << (4 * c);
	}
	return m;
}

//! `a`: the masks of a cell's corners, and-ed
static inline bool
q1_cover_free(uint32_t a, uint32_t ncover)
{
	for (uint32_t c = 0; c < ncover; c++) {
		if (c >= Q1D_COVERS || ((a >> (4 * c)) & 0xf) == 0) {
			return false;
		}
	}
	return true;
}

//! Of the first n indices of idx (six a cell; its corners are indices 0, 1, 2 and 4), those of the free cells first. Returns how many
//! indices they have. `frame`: a vertex's mask whose bit 12 says that its place is well inside the frame's buffer: beyond it there is the
//! frame's black border, which is not free.
static inline uint32_t
q1_cover_split(const uint32_t *mask, const uint16_t *frame, uint32_t ncover, uint16_t *idx, uint32_t n)
{
	uint32_t lo = 0, hi = n;
	while (lo < hi) {
		uint16_t *q = idx + lo;
		if ((frame[q[0]] & frame[q[1]] & frame[q[2]] & frame[q[4]] & (1u << 12)) &&
		    q1_cover_free(mask[q[0]] & mask[q[1]] & mask[q[2]] & mask[q[4]], ncover)) {
			lo += 6;
			continue;
		}
		hi -= 6;
		for (int k = 0; k < 6; k++) {
			const uint16_t t = q[k];
			q[k] = idx[hi + k];
			idx[hi + k] = t;
		}
	}
	return lo;
}
