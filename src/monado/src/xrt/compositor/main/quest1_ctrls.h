// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief The controllers and their laser over the frame, in a picture of their own (Q1D_CTRLS, quest1_direct_proto.h; comp_window_mdp_warp.c).
 *
 * vrcompositor's layer draws them itself at each of Monado's ticks, with their newest pose and the head's, whatever rate vrcompositor's frames
 * have (src/vklayer-steamvr/quest1_ctrls.c says why). The picture holds both eyes, half 0 above half 1, each as large as an eye of the frame.
 *
 * Where a place of the frame's buffer is in it: both are seen from the head, turned between the two. What the head moved in between is not in
 * here: it is in the picture already, whose controllers are drawn from where the head will be.
 *
 * No Monado in here: test_ctrls.c checks it on the PC (tests/test_native.py).
 */
#pragma once

#include "quest1_warp_cover.h"
#include "quest1_warp_soa.h"

//! The rotation that takes a direction seen by a head turned by `from` to what one turned by `to` sees (x, y, z, w): row-major
static inline void
q1_ctrls_turn(const float from[4], const float to[4], float m[9])
{
	// conj(to) * from
	const float ax = -to[0], ay = -to[1], az = -to[2], aw = to[3];
	float q[4] = {aw * from[0] + ax * from[3] + ay * from[2] - az * from[1], aw * from[1] - ax * from[2] + ay * from[3] + az * from[0],
	              aw * from[2] + ax * from[1] - ay * from[0] + az * from[3], aw * from[3] - ax * from[0] - ay * from[1] - az * from[2]};
	const float n = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3], s = n > 1e-12f ? 2.0f / n : 0;
	const float x = q[0], y = q[1], z = q[2], w = q[3];
	const float r[9] = {1 - s * (y * y + z * z), s * (x * y - z * w), s * (x * z + y * w), s * (x * y + z * w), 1 - s * (x * x + z * z),
	                    s * (y * z - x * w), s * (x * z - y * w), s * (y * z + x * w), 1 - s * (x * x + y * y)};
	memcpy(m, r, sizeof(r));
}

//! q1d_stream_half::h for it: the frame's (x, y, 1) in NDC, row 0 at y = +1, to the picture's (x, y, w). tan: an eye's left, right, up, down
static inline void
q1_ctrls_h(const float from[4], const float to[4], const float tan[4], float h[9])
{
	float m[9];
	q1_ctrls_turn(from, to, m);
	const float w = tan[1] - tan[0], t = tan[2] - tan[3], cx = tan[0] + tan[1], cy = tan[2] + tan[3];
	const float dir[3][3] = {{0.5f * w, 0, 0}, {0, 0.5f * t, 0}, {0.5f * cx, 0.5f * cy, -1}}; // what x, y and 1 add to the direction
	for (int k = 0; k < 3; k++) {
		float d[3];
		for (int r = 0; r < 3; r++) {
			d[r] = m[3 * r] * dir[k][0] + m[3 * r + 1] * dir[k][1] + m[3 * r + 2] * dir[k][2];
		}
		const float c = -d[2];
		h[3 * k] = (2 * d[0] - cx * c) / w;
		h[3 * k + 1] = (2 * d[1] - cy * c) / t;
		h[3 * k + 2] = c;
	}
}

//! Of the grid's cells (`grid` a side; six indices each: a, b, c, b, d, c), those that show something of it, into idx. Returns how many indices.
//! `at`: the vertices' places in this eye's part of the picture (0..1), of w x h pixels
static inline uint32_t
q1_ctrls_cells(const struct q1_soa *at, const uint64_t cells[Q1D_CELL_ROWS], float w, float h, int grid, uint16_t *idx)
{
	uint32_t n = 0;
	for (int j = 0; j < grid; j++) {
		for (int i = 0; i < grid; i++) {
			const int a = j * (grid + 1) + i, v[4] = {a, a + 1, a + grid + 1, a + grid + 2};
			float u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
			for (int k = 0; k < 4; k++) {
				u0 = at->u0[v[k]] < u0 ? at->u0[v[k]] : u0, u1 = at->u1[v[k]] > u1 ? at->u1[v[k]] : u1;
				v0 = at->v0[v[k]] < v0 ? at->v0[v[k]] : v0, v1 = at->v1[v[k]] > v1 ? at->v1[v[k]] : v1;
			}
			if (u0 < -5.0f || v0 < -5.0f || u1 < 0 || v1 < 0 || u0 > 1 || v0 > 1 || !q1_cells_any(cells, u0 * w, v0 * h, u1 * w, v1 * h)) {
				continue; // (behind the eye, beside the picture, or nothing there)
			}
			idx[n] = (uint16_t)v[0], idx[n + 1] = (uint16_t)v[1], idx[n + 2] = (uint16_t)v[2];
			idx[n + 3] = (uint16_t)v[1], idx[n + 4] = (uint16_t)v[3], idx[n + 5] = (uint16_t)v[2];
			n += 6;
		}
	}
	return n;
}

//! The places in this eye's part to places in the whole picture: half 0 above half 1
static inline void
q1_ctrls_half(struct q1_soa *at, int half, int n)
{
	for (int k = 0; k < 3; k++) {
		for (int i = 0; i < n; i++) {
			at->v[k][i] = 0.5f * (at->v[k][i] + (float)half);
		}
	}
}

//! What of its eye's part holds something, u0, v0, u1, v1 with a cell more around it. False: nothing
static inline bool
q1_ctrls_bounds(const uint64_t cells[Q1D_CELL_ROWS], float w, float h, float out[4])
{
	uint64_t any = 0;
	int first = -1, last = -1;
	for (int y = 0; y < Q1D_CELL_ROWS; y++) {
		any |= cells[y];
		first = cells[y] != 0 && first < 0 ? y : first;
		last = cells[y] != 0 ? y : last;
	}
	if (any == 0) {
		return false;
	}
	out[0] = (float)((__builtin_ctzll(any) - 1) * Q1D_CELL) / w, out[1] = (float)((first - 1) * Q1D_CELL) / h;
	out[2] = (float)((65 - __builtin_clzll(any)) * Q1D_CELL) / w, out[3] = (float)((last + 2) * Q1D_CELL) / h;
	return true;
}
