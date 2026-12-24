// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief Which cells of the warp's grid show nothing of the frame, only the picture under it (comp_window_mdp_warp.c).
 *
 * vrcompositor's layer says which squares of the frame's buffer something was drawn into (q1d_stream_half's cells). A cell of the warp that
 * reads none of them is drawn with the picture alone: both read there cost 4.8 ms of GPU a frame, the picture alone 2.3 (2026-12-24). Until
 * that evening it was eight rectangles: a laser across the view counted as a quarter of the eye.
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

//! Whether something was drawn into the pixels x0..x1, y0..y1 of the frame's buffer, a texel around them included (bilinear taps)
static inline bool
q1_cells_any(const uint64_t cells[Q1D_CELL_ROWS], float x0, float y0, float x1, float y1)
{
	const float most = Q1D_CELL * 64 - 1;
	const float a = x0 - 1 > 0 ? x0 - 1 : 0, b = y0 - 1 > 0 ? y0 - 1 : 0, c = x1 + 1 < most ? x1 + 1 : most, d = y1 + 1 < most ? y1 + 1 : most;
	if (!(c >= a) || !(d >= b)) {
		return false; // (beside the buffer)
	}
	const int l = (int)a / Q1D_CELL, r = (int)c / Q1D_CELL, t = (int)b / Q1D_CELL, e = (int)d / Q1D_CELL;
	const uint64_t bits = (r - l >= 63 ? ~0ull : (1ull << (r - l + 1)) - 1) << l;
	uint64_t any = 0;
	for (int y = t; y <= e; y++) {
		any |= cells[y];
	}
	return (any & bits) != 0;
}

//! The extremes of each vertex's three channels in the frame's buffer (0..1), and that buffer's size
struct q1_cover_grid
{
	const float *u0, *u1, *v0, *v1;
	float w, h;
	const uint64_t *cells;
	const uint16_t *frame; //!< a vertex's mask whose bit 12 says that its place is well inside the frame's buffer: beyond it there is the
	                       //!< frame's black border, which is not free
};

//! Whether the frame holds nothing where a cell of the grid shows it: its texture coordinates are interpolated between its corners' (vertices a,
//! b, c, d)
static inline bool
q1_cover_free(const struct q1_cover_grid *g, unsigned a, unsigned b, unsigned c, unsigned d)
{
	if (!(g->frame[a] & g->frame[b] & g->frame[c] & g->frame[d] & (1u << 12))) {
		return false;
	}
	const float u0 = q1_least(g->u0[a], g->u0[b], q1_least(g->u0[c], g->u0[d], g->u0[d]));
	const float v0 = q1_least(g->v0[a], g->v0[b], q1_least(g->v0[c], g->v0[d], g->v0[d]));
	const float u1 = -q1_least(-g->u1[a], -g->u1[b], -(g->u1[c] > g->u1[d] ? g->u1[c] : g->u1[d]));
	const float v1 = -q1_least(-g->v1[a], -g->v1[b], -(g->v1[c] > g->v1[d] ? g->v1[c] : g->v1[d]));
	return !q1_cells_any(g->cells, u0 * g->w, v0 * g->h, u1 * g->w, v1 * g->h);
}

//! Of the first n indices of idx (six a cell; its corners are indices 0, 1, 2 and 4), those of the free cells first. Returns how many
//! indices they have.
static inline uint32_t
q1_cover_split(const struct q1_cover_grid *g, uint16_t *idx, uint32_t n)
{
	uint32_t lo = 0, hi = n;
	while (lo < hi) {
		uint16_t *q = idx + lo;
		if (q1_cover_free(g, q[0], q[1], q[2], q[4])) {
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
