// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief The warp's cells at the lens' edge, cut where the panel stops showing the eye's render (comp_window_mdp_warp.c).
 *
 * The panel's corners lie beyond the eye's render and are black: the border of the frame's sampler. A cell across that edge had its inner corners
 * clamped to the render on a head turn (quest1_warp_edge.h) and its outer ones not, so the black began at the inner ones: it walked by up to a
 * cell (36 x 40 pixels) with each vsync's turn, 22,000 of a panel's 2.3 million pixels at 2 degrees (2026-12-30, #226: a black edge that trembles).
 *
 * Where the panel stops showing the render depends on the lens alone. So those cells are cut there once, where the first of the three colours ends (blue: the
 * lens' chromatic aberration spreads them), and only the cells and pieces that show something with the head still are ever drawn; the pass clears the
 * rest to black:
 * - up to that line a piece is like any cell: each corner's place turned, and clamped to the render;
 * - beyond it, where the colours end one after the other, a piece keeps its unturned place along the axis that ends there: each colour's last
 *   pixel fades into the border where it does with the head still.
 * With the head still every place is the one it was: a cut piece interpolates what the whole triangle did. (Cut at each colour's own line, what is beyond the
 * first would turn too, for twice the vertices: 1940 more to the grid's 1681, which the CPU turns for every vsync.)
 *
 * No Monado and no Vulkan in here: test_warp_split.c, and test_edge_fill.c with the shaders (tests/test_native.py).
 */
#pragma once

#include "quest1_warp_edge.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define Q1_SPLIT_GRID 40                                          //!< cells a side
#define Q1_SPLIT_NV ((Q1_SPLIT_GRID + 1) * (Q1_SPLIT_GRID + 1))   //!< the grid's vertices, which come first
#define Q1_SPLIT_MORE 1023                                        //!< at most so many more
#define Q1_SPLIT_CELLS 2600                                       //!< cells and pieces, six indices each

struct q1_split
{
	int n;          //!< vertices beside the grid's
	bool used[Q1_SPLIT_NV]; //!< the grid's own that a cell or a piece has: the others need no place
	uint32_t whole; //!< indices: first those of the grid's whole cells
	uint32_t count; //!< ... then those of the pieces, each as a cell: its corners are indices 0, 1, 2 and 4
	uint16_t idx[Q1_SPLIT_CELLS * 6];
	float x[Q1_SPLIT_MORE], y[Q1_SPLIT_MORE]; //!< on the panel (NDC)
	float still[3][2][Q1_SPLIT_MORE];         //!< each colour's place in the render, u and v, the head still
	uint32_t held[2][Q1_SPLIT_MORE];          //!< whether u stays the still one, and v
};

struct q1_split_vertex
{
	float x, y, at[6];
	int grid; //!< a vertex of the grid, or -1
};

struct q1_split_poly
{
	struct q1_split_vertex v[12];
	int n;
};

//! How far a vertex is on the kept side of a line of the render: where its colour's u or v (at[k]) is `line`; `up`: beyond it is kept
static inline float
q1_split_side(const struct q1_split_vertex *v, int k, float line, bool up)
{
	return up ? v->at[k] - line : line - v->at[k];
}

//! The convex polygon p cut along such a line: what is kept, and the rest
static inline void
q1_split_cut(const struct q1_split_poly *p, int k, float line, bool up, struct q1_split_poly *in, struct q1_split_poly *out)
{
	in->n = out->n = 0;
	for (int i = 0; i < p->n; i++) {
		const struct q1_split_vertex *a = &p->v[i], *b = &p->v[(i + 1) % p->n];
		const float da = q1_split_side(a, k, line, up), db = q1_split_side(b, k, line, up);
		if (da >= 0) {
			in->v[in->n++] = *a;
		}
		if (da <= 0) {
			out->v[out->n++] = *a;
		}
		if ((da > 0 && db < 0) || (da < 0 && db > 0)) {
			// (from the same end whichever of the two pieces or cells beside this edge asks: the same vertex to the last bit, no gap)
			const bool turn = a->x > b->x || (a->x == b->x && a->y > b->y);
			const struct q1_split_vertex *f = turn ? b : a, *t = turn ? a : b;
			const float df = turn ? db : da, dt = turn ? da : db, s = df / (df - dt);
			struct q1_split_vertex c = {.x = f->x + s * (t->x - f->x), .y = f->y + s * (t->y - f->y), .grid = -1};
			for (int m = 0; m < 6; m++) {
				c.at[m] = f->at[m] + s * (t->at[m] - f->at[m]);
			}
			in->v[in->n++] = c;
			out->v[out->n++] = c;
		}
	}
	in->n = in->n < 3 ? 0 : in->n;
	out->n = out->n < 3 ? 0 : out->n;
}

//! The index of a piece's vertex: the grid's own, one made before, or a new one. -1: no room
static inline int
q1_split_index(struct q1_split *s, const struct q1_split_vertex *v, uint8_t held)
{
	if (v->grid >= 0 && held == 0) {
		s->used[v->grid] = true;
		return v->grid;
	}
	for (int i = s->n - 1; i >= 0; i--) {
		if (s->x[i] == v->x && s->y[i] == v->y && (s->held[0][i] | s->held[1][i] << 1) == held) {
			return Q1_SPLIT_NV + i;
		}
	}
	if (s->n == Q1_SPLIT_MORE) {
		return -1;
	}
	const int i = s->n++;
	s->x[i] = v->x, s->y[i] = v->y, s->held[0][i] = held & 1, s->held[1][i] = held >> 1;
	for (int k = 0; k < 6; k++) {
		s->still[k / 2][k % 2][i] = v->at[k];
	}
	return Q1_SPLIT_NV + i;
}

//! A piece as cells
static inline bool
q1_split_add(struct q1_split *s, const struct q1_split_poly *p, uint8_t held)
{
	int at[12];
	for (int i = 0; i < p->n; i++) {
		at[i] = q1_split_index(s, &p->v[i], held);
		if (at[i] < 0) {
			return false;
		}
	}
	for (int i = 1; i + 1 < p->n; i += 2) {
		if (s->count + 6 > Q1_SPLIT_CELLS * 6) {
			return false;
		}
		// around: at[0], at[i], at[i + 1], and at[i + 2] if there is one
		const uint16_t a = (uint16_t)at[0], b = (uint16_t)at[i], d = (uint16_t)at[i + 1], c = i + 2 < p->n ? (uint16_t)at[i + 2] : d;
		const uint16_t q[6] = {a, b, c, b, d, c};
		memcpy(s->idx + s->count, q, sizeof(q));
		s->count += 6;
	}
	return true;
}

//! Every cell of the grid, whole (no lens here, or no room above)
static inline void
q1_split_none(struct q1_split *s)
{
	s->n = 0;
	s->count = 0;
	memset(s->used, true, sizeof(s->used));
	for (int j = 0; j < Q1_SPLIT_GRID; j++) {
		for (int i = 0; i < Q1_SPLIT_GRID; i++) {
			const uint16_t a = (uint16_t)(j * (Q1_SPLIT_GRID + 1) + i), b = a + 1, c = a + Q1_SPLIT_GRID + 1, d = c + 1;
			const uint16_t q[6] = {a, b, c, b, d, c};
			memcpy(s->idx + s->count, q, sizeof(q));
			s->count += 6;
		}
	}
	s->whole = s->count;
}

//! Makes `s` of the grid's vertices with the head still (as the warp's: x, y, then u, v of red, green and blue; those that show the render clamped to
//! it, q1_warp_edge_fill). half: half a pixel of the render, along u and v. False: no room, and the grid is left whole
static inline bool
q1_split_make(struct q1_split *s, const float *still, const float half[2])
{
	s->n = 0;
	s->count = 0;
	memset(s->used, false, sizeof(s->used));
	bool ok = true;
	for (int pass = 0; pass < 2 && ok; pass++) { // the whole cells first
		for (int c = 0; c < Q1_SPLIT_GRID * Q1_SPLIT_GRID && ok; c++) {
			const int a = c / Q1_SPLIT_GRID * (Q1_SPLIT_GRID + 1) + c % Q1_SPLIT_GRID;
			const int corner[4] = {a, a + 1, a + Q1_SPLIT_GRID + 1, a + Q1_SPLIT_GRID + 2};
			struct q1_split_vertex v[4];
			bool whole = true;
			for (int k = 0; k < 4; k++) {
				const float *f = still + 8 * corner[k];
				v[k] = (struct q1_split_vertex){.x = f[0], .y = f[1], .grid = corner[k]};
				memcpy(v[k].at, f + 2, sizeof(v[k].at));
				whole &= f[6] >= half[0] && f[6] <= 1 - half[0] && f[7] >= half[1] && f[7] <= 1 - half[1];
			}
			if (whole != (pass == 0)) {
				continue;
			}
			if (whole) {
				const uint16_t q[6] = {(uint16_t)a, (uint16_t)(a + 1), (uint16_t)corner[2], (uint16_t)(a + 1), (uint16_t)corner[3], (uint16_t)corner[2]};
				memcpy(s->idx + s->count, q, sizeof(q));
				s->count += 6;
				for (int k = 0; k < 4; k++) {
					s->used[corner[k]] = true;
				}
				continue;
			}
			for (int t = 0; t < 2 && ok; t++) {
				struct q1_split_poly part[4] = {{.v = {v[t], v[1 + 2 * t], v[2]}, .n = 3}};
				uint8_t held[4] = {0};
				int n = 1;
				for (int axis = 0; axis < 2; axis++) {
					for (int i = 0, had = n; i < had; i++) {
						// (a cell is far smaller than the render: one of its two ends at most)
						bool low = false;
						for (int k = 0; k < part[i].n; k++) {
							low |= part[i].v[k].at[4 + axis] < half[axis];
						}
						const struct q1_split_poly p = part[i];
						q1_split_cut(&p, 4 + axis, low ? half[axis] : 1 - half[axis], low, &part[i], &part[n]);
						bool shows = false; // red ends last
						for (int k = 0; k < part[n].n; k++) {
							shows |= q1_split_side(&part[n].v[k], axis, low ? -half[axis] : 1 + half[axis], low) > 0;
						}
						held[n] = held[i] | (uint8_t)(1u << axis);
						n += shows;
					}
				}
				for (int i = 0; i < n && ok; i++) {
					ok = part[i].n < 3 || q1_split_add(s, &part[i], held[i]);
				}
			}
		}
		if (pass == 0) {
			s->whole = s->count;
		}
	}
	if (!ok) {
		q1_split_none(s);
	}
	return ok;
}

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize("O3", "no-math-errno", "no-trapping-math")
#endif

//! The places of the vertices beside the grid's, into `out` (8 floats each, as the grid's): turned as the grid's are. top, bot: the rotations (row-major)
//! of the panel's first and last row, which are lit one after the other, and in between evenly (over the 4 degrees of a quick turn that is
//! half a pixel from the grid's own); l, r, u, d: the tangents of the render's edges. One kind of value after the other, for NEON: 657 vertices
static inline void
q1_split_turn(const struct q1_split *s, const float top[9], const float bot[9], float l, float r, float u, float d, const float half[2], float *restrict out)
{
	const float w = r - l, h = u - d, iw = 1 / w, ih = 1 / h, u0 = half[0], u1 = 1 - half[0], v0 = half[1], v1 = 1 - half[1];
	float m[9], by[9]; // (at the panel's middle, and for each of its halves)
	for (int k = 0; k < 9; k++) {
		m[k] = 0.5f * (top[k] + bot[k]), by[k] = 0.5f * (bot[k] - top[k]);
	}
	for (int i = 0; i < s->n; i++) {
		out[8 * i] = s->x[i], out[8 * i + 1] = s->y[i];
	}
	for (int k = 0; k < 3; k++) {
		float tu[Q1_SPLIT_MORE + 1], tv[Q1_SPLIT_MORE + 1];
		const float *restrict su = s->still[k][0], *restrict sv = s->still[k][1], *restrict at = s->y;
		for (int i = 0; i < s->n; i++) {
			const float x = l + su[i] * w, y = u - sv[i] * h, f = at[i];
			const float a = (m[0] + f * by[0]) * x + (m[1] + f * by[1]) * y - (m[2] + f * by[2]);
			const float b = (m[3] + f * by[3]) * x + (m[4] + f * by[4]) * y - (m[5] + f * by[5]);
			const float c = (m[8] + f * by[8]) - (m[6] + f * by[6]) * x - (m[7] + f * by[7]) * y; // how far in front of the eye
			const float z = 1 / (c > 0.05f ? c : 0.05f);
			const float p = (a * z - l) * iw, q = (u - b * z) * ih;
			const float pc = p < u0 ? u0 : p > u1 ? u1 : p, qc = q < v0 ? v0 : q > v1 ? v1 : q; // (q1_warp_edge_fill)
			tu[i] = s->held[0][i] ? su[i] : pc;
			tv[i] = s->held[1][i] ? sv[i] : qc;
		}
		for (int i = 0; i < s->n; i++) {
			out[8 * i + 2 + 2 * k] = tu[i], out[8 * i + 3 + 2 * k] = tv[i];
		}
	}
}

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
