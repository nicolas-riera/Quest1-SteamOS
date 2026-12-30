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
#define Q1_SPLIT_NV ((Q1_SPLIT_GRID + 1) * (Q1_SPLIT_GRID + 1))   //!< the grid's vertices
#define Q1_SPLIT_MORE 1020                                        //!< at most so many more
#define Q1_SPLIT_ALL (Q1_SPLIT_NV + 3 + Q1_SPLIT_MORE)            //!< room for both, each up to a multiple of four
#define Q1_SPLIT_CELLS 2600                                       //!< cells and pieces, six indices each
_Static_assert(Q1_SPLIT_ALL % 4 == 0, "four at a time");

//! The vertices that the warp turns for each vsync, and nothing else: first those of the grid that a cell or a piece has, row after row (some 330 of its 1681
//! are never seen), then the cuts'. Each kind of value apart, for NEON (quest1_warp_soa.h).
struct q1_split
{
	int grid;                        //!< vertices of the grid
	int cuts;                        //!< the first of the others, a multiple of four
	int n;                           //!< all, up to a multiple of four
	int start[Q1_SPLIT_GRID + 2];    //!< each of the grid's rows' first, and the end
	uint32_t cells[Q1_SPLIT_GRID + 1]; //!< each row of whole cells' first index, and the end
	uint32_t whole;                  //!< indices: first those of the grid's whole cells
	uint32_t count;                  //!< ... then those of the pieces, each as a cell: its corners are indices 0, 1, 2 and 4
	uint16_t idx[Q1_SPLIT_CELLS * 6];
	float x[Q1_SPLIT_ALL], y[Q1_SPLIT_ALL];               //!< on the panel (NDC)
	float tx[3][Q1_SPLIT_ALL], ty[3][Q1_SPLIT_ALL];       //!< each colour's direction with the head still, tangents
	float still[3][2][Q1_SPLIT_ALL];                      //!< (the cuts' alone) each colour's place in the render, u and v, the head still
	uint32_t held[2][Q1_SPLIT_ALL];                       //!< (the same) whether u stays the still one, and v
} __attribute__((aligned(16)));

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

//! The index of a piece's vertex, while they are made: the grid's own, one made before, or a new one after the grid's. -1: no room
static inline int
q1_split_index(struct q1_split *s, const struct q1_split_vertex *v, uint8_t held)
{
	if (v->grid >= 0 && held == 0) {
		return v->grid;
	}
	for (int i = s->n - 1; i >= Q1_SPLIT_NV; i--) {
		if (s->x[i] == v->x && s->y[i] == v->y && (s->held[0][i] | s->held[1][i] << 1) == held) {
			return i;
		}
	}
	if (s->n == Q1_SPLIT_NV + Q1_SPLIT_MORE) {
		return -1;
	}
	const int i = s->n++;
	s->x[i] = v->x, s->y[i] = v->y, s->held[0][i] = held & 1, s->held[1][i] = held >> 1;
	for (int k = 0; k < 6; k++) {
		s->still[k / 2][k % 2][i] = v->at[k];
	}
	return i;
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

//! The grid's vertices as they lie on the panel, all of them, with each colour's direction (dir: x and y of red, green and blue, tangents)
static inline void
q1_split_grid(struct q1_split *s, const float (*dir)[6])
{
	for (int n = 0; n < Q1_SPLIT_NV; n++) {
		s->x[n] = 2.0f * ((float)(n % (Q1_SPLIT_GRID + 1)) / Q1_SPLIT_GRID) - 1.0f;
		s->y[n] = 2.0f * ((float)(n / (Q1_SPLIT_GRID + 1)) / Q1_SPLIT_GRID) - 1.0f;
		for (int k = 0; k < 3; k++) {
			s->tx[k][n] = dir[n][2 * k], s->ty[k][n] = dir[n][2 * k + 1];
		}
		s->held[0][n] = s->held[1][n] = 0;
	}
}

//! Vertex `from` to the place `to`
static inline void
q1_split_move(struct q1_split *s, int from, int to)
{
	s->x[to] = s->x[from], s->y[to] = s->y[from], s->held[0][to] = s->held[0][from], s->held[1][to] = s->held[1][from];
	for (int k = 0; k < 3; k++) {
		s->tx[k][to] = s->tx[k][from], s->ty[k][to] = s->ty[k][from];
		s->still[k][0][to] = s->still[k][0][from], s->still[k][1][to] = s->still[k][1][from];
	}
}

//! The cells are made (their vertices: the grid's, then the cuts' from Q1_SPLIT_NV on): only the vertices that they have stay, the grid's first, then the
//! cuts'; each kind up to a multiple of four, with its last one again
static inline void
q1_split_pack(struct q1_split *s)
{
	uint16_t to[Q1_SPLIT_ALL];
	bool used[Q1_SPLIT_ALL] = {false};
	for (uint32_t i = 0; i < s->count; i++) {
		used[s->idx[i]] = true;
	}
	int n = 0;
	for (int i = 0; i < Q1_SPLIT_NV; i++) {
		if (i % (Q1_SPLIT_GRID + 1) == 0) {
			s->start[i / (Q1_SPLIT_GRID + 1)] = n;
		}
		if (used[i]) {
			q1_split_move(s, i, n);
			to[i] = (uint16_t)n++;
		}
	}
	s->start[Q1_SPLIT_GRID + 1] = s->grid = n;
	s->cuts = (n + 3) & ~3;
	// (cells that were cut leave corners beyond the edge unused, far more than the padding: the cuts move down, and nothing over them)
	for (; n < s->cuts; n++) {
		q1_split_move(s, s->grid - 1, n);
	}
	for (int i = Q1_SPLIT_NV; i < s->n; i++) {
		q1_split_move(s, i, n);
		to[i] = (uint16_t)n++;
	}
	for (; n % 4 != 0; n++) {
		q1_split_move(s, n - 1, n);
	}
	s->n = n;
	for (uint32_t i = 0; i < s->count; i++) {
		s->idx[i] = to[s->idx[i]];
	}
}

//! A whole cell of the grid
static inline void
q1_split_whole(struct q1_split *s, int cell)
{
	const uint16_t a = (uint16_t)(cell / Q1_SPLIT_GRID * (Q1_SPLIT_GRID + 1) + cell % Q1_SPLIT_GRID), b = a + 1, c = a + Q1_SPLIT_GRID + 1, d = c + 1;
	const uint16_t q[6] = {a, b, c, b, d, c};
	memcpy(s->idx + s->count, q, sizeof(q));
	s->count += 6;
}

//! Every cell of the grid, whole (no lens here, or no room above)
static inline void
q1_split_none(struct q1_split *s, const float (*dir)[6])
{
	s->n = Q1_SPLIT_NV;
	s->count = 0;
	q1_split_grid(s, dir);
	for (int c = 0; c < Q1_SPLIT_GRID * Q1_SPLIT_GRID; c++) {
		if (c % Q1_SPLIT_GRID == 0) {
			s->cells[c / Q1_SPLIT_GRID] = s->count;
		}
		q1_split_whole(s, c);
	}
	s->cells[Q1_SPLIT_GRID] = s->whole = s->count;
	q1_split_pack(s);
}

//! Makes `s` for a lens: dir, each vertex of the grid's directions by colour (q1_split_grid); tan: the tangents of the render's left, right, upper and lower
//! edge; half: half a pixel of the render, along u and v. False: no room, and the grid is left whole
static inline bool
q1_split_make(struct q1_split *s, const float (*dir)[6], const float tan[4], const float half[2])
{
	const float w = tan[1] - tan[0], h = tan[2] - tan[3];
	s->n = Q1_SPLIT_NV;
	s->count = 0;
	q1_split_grid(s, dir);
	bool ok = true;
	for (int pass = 0; pass < 2 && ok; pass++) { // the whole cells first
		for (int c = 0; c < Q1_SPLIT_GRID * Q1_SPLIT_GRID && ok; c++) {
			if (pass == 0 && c % Q1_SPLIT_GRID == 0) {
				s->cells[c / Q1_SPLIT_GRID] = s->count;
			}
			const int a = c / Q1_SPLIT_GRID * (Q1_SPLIT_GRID + 1) + c % Q1_SPLIT_GRID;
			const int corner[4] = {a, a + 1, a + Q1_SPLIT_GRID + 1, a + Q1_SPLIT_GRID + 2};
			struct q1_split_vertex v[4];
			bool whole = true;
			for (int k = 0; k < 4; k++) {
				const float *d = dir[corner[k]];
				const bool seen = q1_warp_edge_seen(d[2], d[3], tan[0], tan[1], tan[3], tan[2]); // (green's)
				v[k] = (struct q1_split_vertex){.x = s->x[corner[k]], .y = s->y[corner[k]], .grid = corner[k]};
				for (int m = 0; m < 3; m++) {
					v[k].at[2 * m] = q1_warp_edge_fill((d[2 * m] - tan[0]) / w, seen, half[0]);
					v[k].at[2 * m + 1] = q1_warp_edge_fill((tan[2] - d[2 * m + 1]) / h, seen, half[1]);
				}
				whole &= v[k].at[4] >= half[0] && v[k].at[4] <= 1 - half[0] && v[k].at[5] >= half[1] && v[k].at[5] <= 1 - half[1];
			}
			if (whole != (pass == 0)) {
				continue;
			}
			if (whole) {
				q1_split_whole(s, c);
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
						struct q1_split_poly out, black;
						q1_split_cut(&p, 4 + axis, low ? half[axis] : 1 - half[axis], low, &part[i], &out);
						q1_split_cut(&out, axis, low ? -half[axis] : 1 + half[axis], low, &part[n], &black); // (red ends last)
						held[n] = held[i] | (uint8_t)(1u << axis);
						n += part[n].n > 0;
					}
				}
				for (int i = 0; i < n && ok; i++) {
					ok = part[i].n < 3 || q1_split_add(s, &part[i], held[i]);
				}
			}
		}
		if (pass == 0) {
			s->cells[Q1_SPLIT_GRID] = s->whole = s->count;
		}
	}
	if (!ok) {
		q1_split_none(s, dir);
		return false;
	}
	for (int i = Q1_SPLIT_NV; i < s->n; i++) { // the directions of the cuts
		for (int k = 0; k < 3; k++) {
			s->tx[k][i] = tan[0] + s->still[k][0][i] * w, s->ty[k][i] = tan[2] - s->still[k][1][i] * h;
		}
	}
	q1_split_pack(s);
	return true;
}
