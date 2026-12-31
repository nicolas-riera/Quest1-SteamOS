// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief Where a big panel of SteamVR's lies (Steam's page on the dashboard), so that Monado reads its texture itself
 * (struct q1d_page_half; docs/performance.md, 2026-12-24).
 *
 * vrcompositor drew the page into each eye, and Monado's warp read that: 1920 texels made ~750 pixels, then ~1100 on the panel, and all of
 * it written to memory and read back, twice. Now the layer leaves the inside of the page out of the eye (quest1_page.c) and says where it
 * would have been: the ray of each place of the eye's buffer in the panel's own space, and the panel, flat or a part of a cylinder, as
 * SteamVR's vertex shader bends it. The warp takes the page's texture coordinates from that.
 *
 * No Monado and no Vulkan in here: test_page.c (tests/test_native.py).
 */
#pragma once

#include "quest1_direct_proto.h"
#include "quest1_warp_cover.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

//! What the draw's uniforms and its mesh say of the panel
struct q1_page_draw
{
	const float *model, *view, *proj; //!< 4x4, row-major
	float sy, ty;     //!< the mesh's y after its own transform: sy * y + ty
	float sx, tx;     //!< the same for x (flat panels)
	bool curved;
	float radius, span, start; //!< a vertex at texture coordinate s of the mesh lies at the angle s * span - start
	float ax, bx, ay, by;      //!< the mesh's texture coordinates by its position: ax + bx * x, ay + by * y
	float uv0[2], uv1[2];      //!< the texture's part, by the mesh's coordinates 0 and 1
};

//! The place in the eye's buffer (u, v; row 0 first) of the panel's point at the mesh's texture coordinates s, t. False: behind the eye
static inline bool
q1_page_project(const struct q1_page_draw *d, float s, float t, float uv[2])
{
	const float y = d->sy * (t - d->ay) / d->by + d->ty;
	float p[3];
	if (d->curved) {
		const float a = s * d->span - d->start;
		p[0] = sinf(a) * d->radius, p[1] = y, p[2] = (1.0f - cosf(a)) * d->radius;
	} else {
		p[0] = d->sx * (s - d->ax) / d->bx + d->tx, p[1] = y, p[2] = 0;
	}
	float w[3], e[3];
	for (int r = 0; r < 3; r++) {
		w[r] = d->model[r * 4] * p[0] + d->model[r * 4 + 1] * p[1] + d->model[r * 4 + 2] * p[2] + d->model[r * 4 + 3];
	}
	for (int r = 0; r < 3; r++) {
		e[r] = d->view[r * 4] * w[0] + d->view[r * 4 + 1] * w[1] + d->view[r * 4 + 2] * w[2] + d->view[r * 4 + 3];
	}
	if (e[2] > -0.05f) {
		return false;
	}
	uv[0] = 0.5f + 0.5f * (d->proj[0] * e[0] + d->proj[2] * e[2]) / -e[2];
	uv[1] = 0.5f - 0.5f * (d->proj[5] * e[1] + d->proj[6] * e[2]) / -e[2];
	return true;
}

//! The place (u, v) of the eye's buffer on the panel: its texture coordinates, and how far in front of the eye it is there. False: the
//! ray does not meet it. Beyond the panel's edges the coordinates go on (a warp cell across them is interpolated).
static inline bool
q1_page_uv(const struct q1d_page_half *p, float u, float v, float uv[2], float *depth)
{
	const float x = 2.0f * u - 1.0f, y = 1.0f - 2.0f * v;
	float d[3], t, s;
	for (int i = 0; i < 3; i++) {
		d[i] = p->d[0][i] * x + p->d[1][i] * y + p->d[2][i];
	}
	if (p->radius > 0) {
		// the cylinder's axis is at (0, radius) of x and z, and the panel around z = 0: the farther of the two places
		const float oz = p->o[2] - p->radius;
		const float a = d[0] * d[0] + d[2] * d[2], b = p->o[0] * d[0] + oz * d[2];
		const float c = p->o[0] * p->o[0] + oz * oz - p->radius * p->radius, q = b * b - a * c;
		if (a < 1e-9f || q < 0) {
			return false;
		}
		t = (sqrtf(q) - b) / a;
		s = atan2f(p->o[0] + t * d[0], -(oz + t * d[2]));
	} else {
		if (fabsf(d[2]) < 1e-6f) {
			return false;
		}
		t = -p->o[2] / d[2];
		s = p->o[0] + t * d[0];
	}
	if (!(t > 0.05f)) {
		return false;
	}
	uv[0] = p->s[0] + p->s[1] * s;
	uv[1] = p->t[0] + p->t[1] * (p->o[1] + t * d[1]);
	if (depth != NULL) {
		*depth = t; // (the rays are one long along the view)
	}
	return true;
}

//! Makes `p` of the draw, for an eye's buffer of w x h pixels. False when it is not such a panel, or too little of it is upright in the
//! eye: then it is drawn as ever.
static inline bool
q1_page_make(const struct q1_page_draw *d, int w, int h, struct q1d_page_half *p)
{
	const float *P = d->proj, *M = d->model, *V = d->view;
	memset(p, 0, sizeof(*p));
	if (!(P[0] > 0 && P[5] > 0) || P[1] != 0 || P[3] != 0 || P[4] != 0 || P[7] != 0 || P[12] != 0 || P[13] != 0 || P[14] != -1 ||
	    P[15] != 0 || d->sy == 0 || d->by == 0 || (d->curved ? !(d->radius > 0.05f) || !(d->span > 0) : d->sx == 0 || d->bx == 0)) {
		return false;
	}
	// the panel's space to the eye's, and back
	float a[9], t[3], inv[9];
	for (int r = 0; r < 3; r++) {
		for (int c = 0; c < 3; c++) {
			a[r * 3 + c] = V[r * 4] * M[c] + V[r * 4 + 1] * M[4 + c] + V[r * 4 + 2] * M[8 + c];
		}
		t[r] = V[r * 4] * M[3] + V[r * 4 + 1] * M[7] + V[r * 4 + 2] * M[11] + V[r * 4 + 3];
	}
	const float det = a[0] * (a[4] * a[8] - a[5] * a[7]) - a[1] * (a[3] * a[8] - a[5] * a[6]) + a[2] * (a[3] * a[7] - a[4] * a[6]);
	if (!(fabsf(det) > 1e-9f)) {
		return false;
	}
	inv[0] = (a[4] * a[8] - a[5] * a[7]) / det, inv[1] = (a[2] * a[7] - a[1] * a[8]) / det, inv[2] = (a[1] * a[5] - a[2] * a[4]) / det;
	inv[3] = (a[5] * a[6] - a[3] * a[8]) / det, inv[4] = (a[0] * a[8] - a[2] * a[6]) / det, inv[5] = (a[2] * a[3] - a[0] * a[5]) / det;
	inv[6] = (a[3] * a[7] - a[4] * a[6]) / det, inv[7] = (a[1] * a[6] - a[0] * a[7]) / det, inv[8] = (a[0] * a[4] - a[1] * a[3]) / det;
	const float dir[3][3] = {{1 / P[0], 0, 0}, {0, 1 / P[5], 0}, {P[2] / P[0], P[6] / P[5], -1}};
	for (int r = 0; r < 3; r++) {
		p->o[r] = -(inv[r * 3] * t[0] + inv[r * 3 + 1] * t[1] + inv[r * 3 + 2] * t[2]);
		for (int k = 0; k < 3; k++) {
			p->d[k][r] = inv[r * 3] * dir[k][0] + inv[r * 3 + 1] * dir[k][1] + inv[r * 3 + 2] * dir[k][2];
		}
	}
	p->radius = d->curved ? d->radius : 0;
	// the mesh's coordinates by the place on the panel, then the texture's
	const float s0 = d->curved ? d->start / d->span : d->ax - d->bx * d->tx / d->sx, s1 = d->curved ? 1 / d->span : d->bx / d->sx;
	const float t0 = d->ay - d->by * d->ty / d->sy, t1 = d->by / d->sy;
	p->s[0] = d->uv0[0] + (d->uv1[0] - d->uv0[0]) * s0, p->s[1] = (d->uv1[0] - d->uv0[0]) * s1;
	p->t[0] = d->uv0[1] + (d->uv1[1] - d->uv0[1]) * t0, p->t[1] = (d->uv1[1] - d->uv0[1]) * t1;
	// the largest upright rectangle its four edges leave free (bent and turned as they are): the innermost place of each
	float in[4] = {-1e9f, -1e9f, 1e9f, 1e9f}, mid[2];
	if (!q1_page_project(d, 0.5f, 0.5f, mid)) {
		return false;
	}
	for (int k = 0; k <= 16; k++) {
		const float f = (float)k / 16;
		const float at[4][2] = {{0, f}, {1, f}, {f, 0}, {f, 1}};
		for (int e = 0; e < 4; e++) {
			float uv[2];
			if (!q1_page_project(d, at[e][0], at[e][1], uv)) {
				return false;
			}
			const int axis = e >> 1;
			if (uv[axis] < mid[axis]) {
				in[axis] = fmaxf(in[axis], uv[axis]);
			} else {
				in[2 + axis] = fminf(in[2 + axis], uv[axis]);
			}
		}
	}
	// a little inside its smoothed edges, and off the eye's border, where the warp has its black one
	const float mx = 3.0f / (float)w, my = 3.0f / (float)h, bx = 8.0f / (float)w, by = 8.0f / (float)h;
	p->rect[0] = fmaxf(in[0] + mx, bx), p->rect[1] = fmaxf(in[1] + my, by);
	p->rect[2] = fminf(in[2] - mx, 1.0f - bx), p->rect[3] = fminf(in[3] - my, 1.0f - by);
	return (p->rect[2] - p->rect[0]) * (float)w >= 200 && (p->rect[3] - p->rect[1]) * (float)h >= 120;
}

/*
 * What else is drawn over the page's part of the eye.
 */

//! Something drawn into the eye: where (u0, v0, u1, v1), and how far in front of the eye its middle and its nearest corner are (0: not
//! known)
struct q1_page_other
{
	float rect[4], mid, near;
};

enum q1_page_over
{
	Q1_PAGE_OVER_NOT,    //!< not over the page's part, or in front of it: drawn as ever, it lies over the page
	Q1_PAGE_OVER_HIDDEN, //!< all of it behind the page: what of it lies over the page's part is not to be seen
	Q1_PAGE_OVER_MIXED,  //!< not known, or through the page: only the depth buffer can tell
};

//! Which of them `o` is, and with Q1_PAGE_OVER_HIDDEN the part of the page it lies over (`part`)
static inline enum q1_page_over
q1_page_other_is(const struct q1d_page_half *p, const struct q1_page_other *o, float part[4])
{
	part[0] = fmaxf(o->rect[0], p->rect[0]), part[1] = fmaxf(o->rect[1], p->rect[1]);
	part[2] = fminf(o->rect[2], p->rect[2]), part[3] = fminf(o->rect[3], p->rect[3]);
	if (part[2] <= part[0] || part[3] <= part[1]) {
		return Q1_PAGE_OVER_NOT;
	}
	// the page's depth over that part: its middle and its corners
	float far = 0, mid = 0;
	for (int k = 0; k < 5; k++) {
		const float u = k == 4 ? 0.5f * (part[0] + part[2]) : part[(k & 1) * 2];
		const float v = k == 4 ? 0.5f * (part[1] + part[3]) : part[1 + (k >> 1) * 2];
		float uv[2], at;
		if (!q1_page_uv(p, u, v, uv, &at)) {
			return Q1_PAGE_OVER_MIXED;
		}
		far = fmaxf(far, at);
		mid = at;
	}
	if (!(o->mid > 0)) {
		return Q1_PAGE_OVER_MIXED;
	}
	if (o->mid <= mid + 0.05f) {
		return Q1_PAGE_OVER_NOT;
	}
	return o->near > far + 0.05f ? Q1_PAGE_OVER_HIDDEN : Q1_PAGE_OVER_MIXED;
}

//! Whether the page can be left out of an eye that holds the n things of `o` already. The parts of it that hidden ones were drawn over are to
//! be made transparent again (`clear`, *nclear of them, `max` at most): so none where something in front lies as well.
static inline bool
q1_page_fits(const struct q1d_page_half *p, const struct q1_page_other *o, unsigned n, float clear[][4], unsigned max, unsigned *nclear)
{
	*nclear = 0;
	for (unsigned k = 0; k < n; k++) {
		float part[4];
		const enum q1_page_over is = q1_page_other_is(p, &o[k], part);
		if (is == Q1_PAGE_OVER_MIXED || (is == Q1_PAGE_OVER_HIDDEN && *nclear == max)) {
			return false;
		}
		if (is == Q1_PAGE_OVER_HIDDEN) {
			memcpy(clear[(*nclear)++], part, sizeof(part));
		}
	}
	for (unsigned c = 0; c < *nclear; c++) {
		for (unsigned k = 0; k < n; k++) {
			float part[4];
			if (o[k].rect[0] < clear[c][2] && o[k].rect[2] > clear[c][0] && o[k].rect[1] < clear[c][3] && o[k].rect[3] > clear[c][1] &&
			    q1_page_other_is(p, &o[k], part) != Q1_PAGE_OVER_HIDDEN) {
				return false;
			}
		}
	}
	return true;
}

/*
 * The warp's cells.
 */

//! From how many texels of the panel's texture a pixel of the panels on its half-size level is read, and down to how many it stays so.
//! SteamVR's settings (1860x2048) have 2.05: bilinear reads leave texels out there, and the full size costs the warp 1 ms more, its texels
//! lying apart in memory, uncompressed (over a stream at 104 Hz, 2026-12-25). Against the picture filtered as it should be, the half size
//! is the closer one from 1.7 on: 11.0 of 255 off at 1.87, the full size 12.9; at 1.5 it is 13.2 to 9.3 (docs/performance.md).
#define Q1_PAGE_HALF_FROM 1.72f
#define Q1_PAGE_HALF_TO 1.6f

//! The level of a panel's texture that the warp reads, 0 or 1, at `density` texels a pixel (0: not known); `was` the last one's.
//! `levels`: 1 when it has no half size, or one that may be older than its picture, as Steam's page (quest1_page_ring.h)
static inline uint32_t
q1_page_level(uint32_t was, float density, uint32_t levels)
{
	return levels > 1 && (density >= Q1_PAGE_HALF_FROM || (was == 1 && (density >= Q1_PAGE_HALF_TO || density <= 0))) ? 1 : 0;
}

//! How far inside of the page's rectangle, in pixels of the frame's buffer, the frame still holds the page or a tap reads some of it: the layer
//! leaves it out from the second whole pixel inside on (qpg_hole, quest1_pagecut.c), 2 to 3 pixels, and a tap reaches half of one further
#define Q1_PAGE_JOIN 3.5f

//! Of a vertex whose three channels lie at uv (u, v each) in the frame's buffer of w x h: bits 0-3 when all three are left of the page's
//! rectangle, right of it, above, below; bit 4 when all three are so far in it that the frame holds nothing of the page there.
//! 2026-12-30: bit 4 was set from the rectangle's edge on, and a cell that began in the 3.5 pixels beyond it was drawn by the shader that does
//! not know of the join: a dark line along each such cell's side, in other cells with each turn of the head (test_page_join.c)
static inline uint8_t
q1_page_mask(const float uv[6], const float r[4], float w, float h)
{
	const float jx = Q1_PAGE_JOIN / w, jy = Q1_PAGE_JOIN / h;
	const float u0 = q1_least(uv[0], uv[2], uv[4]), u1 = -q1_least(-uv[0], -uv[2], -uv[4]);
	const float v0 = q1_least(uv[1], uv[3], uv[5]), v1 = -q1_least(-uv[1], -uv[3], -uv[5]);
	return (uint8_t)((u1 <= r[0]) | (u0 >= r[2]) << 1 | (v1 <= r[1]) << 2 | (v0 >= r[3]) << 3 |
	                 (u0 >= r[0] + jx && u1 <= r[2] - jx && v0 >= r[1] + jy && v1 <= r[3] - jy) << 4);
}

//! Of n indices (six a cell; its corners are indices 0, 1, 2 and 4) the cells that show some of the page go to the end: those across its
//! rectangle's edge or the join first (`edge` indices), then those wholly inside of both (`in`). Returns how many indices are left before them.
static inline uint32_t
q1_page_split(const uint8_t *mask, uint16_t *idx, uint32_t n, uint32_t *edge, uint32_t *in)
{
	uint32_t lo = 0, mid = n, hi = n; // [0, lo) none, [mid, hi) edge, [hi, n) in
	while (lo < mid) {
		uint16_t *q = idx + lo, c[6];
		const uint8_t a = mask[q[0]] & mask[q[1]] & mask[q[2]] & mask[q[4]];
		if (a & 0xf) {
			lo += 6;
			continue;
		}
		memcpy(c, q, sizeof(c));
		mid -= 6;
		memcpy(q, idx + mid, sizeof(c)); // (one not looked at yet)
		if (a & 0x10) {
			hi -= 6;
			memcpy(idx + mid, idx + hi, sizeof(c));
			memcpy(idx + hi, c, sizeof(c));
		} else {
			memcpy(idx + mid, c, sizeof(c));
		}
	}
	*edge = hi - mid;
	*in = n - hi;
	return lo;
}
