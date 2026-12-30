// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief The warp's per-vertex work, four vertices at a time.
 *
 * Each vsync the warp takes the vertices of a panel (quest1_warp_split.h: 1681 then, some 2000 now) through the picture's re-projection, a panel's cylinder and the places something was
 * drawn at, three colour channels each. One vertex after the other, with the mesh of the frame itself, that was 1.9 ms of CPU of the 9.6 a
 * vsync has at 104 Hz: the commit then came too late 300 times a minute as soon as Steam worked (2026-12-24). As arrays of one kind of value
 * each, without a branch, the compiler makes NEON of them.
 *
 * The same values as the functions they stand for (quest1_page.h, quest1_warp_cover.h): test_warp_soa.c.
 */
#pragma once

#include "quest1_page.h"
#include "quest1_warp_cover.h"
#include "quest1_warp_split.h"

#ifdef __aarch64__
#include <arm_neon.h>
#endif

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC push_options
#pragma GCC optimize("O3", "no-math-errno", "no-trapping-math", "finite-math-only", "no-signed-zeros")
#endif

//! Vertices: the grid's and those of the cells cut at the lens' edge. Every function here takes a multiple of four of them, and works on `n & ~3`: the
//! compiler then makes no scalar end for the rest. (2026-12-30: with a count that it did not know, as it had with 1681, that and what
//! it no longer unrolled were a good part of 0.4 ms a vsync.)
#define Q1_SOA_N Q1_SPLIT_ALL

struct q1_soa
{
	float u[3][Q1_SOA_N], v[3][Q1_SOA_N]; //!< each channel's place
	float u0[Q1_SOA_N], u1[Q1_SOA_N], v0[Q1_SOA_N], v1[Q1_SOA_N]; //!< the least and the most of the three
} __attribute__((aligned(16)));

static inline void
q1_soa_extremes(struct q1_soa *restrict s, int n)
{
	n &= ~3;
	for (int i = 0; i < n; i++) {
		const float a = s->u[0][i], b = s->u[1][i], c = s->u[2][i], d = a < b ? a : b, e = a < b ? b : a;
		s->u0[i] = d < c ? d : c;
		s->u1[i] = e < c ? c : e;
	}
	for (int i = 0; i < n; i++) {
		const float a = s->v[0][i], b = s->v[1][i], c = s->v[2][i], d = a < b ? a : b, e = a < b ? b : a;
		s->v0[i] = d < c ? d : c;
		s->v1[i] = e < c ? c : e;
	}
}

//! The places of the vertices from `at` in the frame's buffer, up to `to` and at most three more: turned by the rotation m (row-major) and clamped to the render
//! (q1_warp_edge_fill). by: what the rotation has more for each unit down the panel (y), or NULL; then those that `held` says stay where they
//! are with the head still. tan: the tangents of the render's left, right, upper and lower edge
static inline void
q1_soa_turn_some(const struct q1_split *restrict s, struct q1_soa *restrict o, int at, int to, const float m[9], const float *by, const float tan[4], const float half[2])
{
	const float iw = 1 / (tan[1] - tan[0]), ih = 1 / (tan[2] - tan[3]), l = tan[0], u = tan[2];
	const float u0 = half[0], u1 = 1 - half[0], v0 = half[1], v1 = 1 - half[1];
	const float m0 = m[0], m1 = m[1], m2 = m[2], m3 = m[3], m4 = m[4], m5 = m[5], m6 = m[6], m7 = m[7], m8 = m[8];
	const int n = (to - at + 3) & ~3;
	for (int k = 0; k < 3; k++) {
		const float *restrict tx = s->tx[k] + at, *restrict ty = s->ty[k] + at;
		float *restrict ou = o->u[k] + at, *restrict ov = o->v[k] + at;
		if (by == NULL) {
			for (int i = 0; i < n; i++) {
				const float x = tx[i], y = ty[i], c = m8 - m6 * x - m7 * y; // (how far in front of the eye)
				const float z = 1 / (c > 0.05f ? c : 0.05f);
				const float p = ((m0 * x + m1 * y - m2) * z - l) * iw, q = (u - (m3 * x + m4 * y - m5) * z) * ih;
				const float pl = p < u0 ? u0 : p, ql = q < v0 ? v0 : q;
				ou[i] = pl > u1 ? u1 : pl;
				ov[i] = ql > v1 ? v1 : ql;
			}
			continue;
		}
		const float b0 = by[0], b1 = by[1], b2 = by[2], b3 = by[3], b4 = by[4], b5 = by[5], b6 = by[6], b7 = by[7], b8 = by[8];
		const float *restrict f = s->y + at, *restrict su = s->still[k][0] + at, *restrict sv = s->still[k][1] + at;
		const uint32_t *restrict hu = s->held[0] + at, *restrict hv = s->held[1] + at;
		for (int i = 0; i < n; i++) {
			const float x = tx[i], y = ty[i], e = f[i], c = (m8 + e * b8) - (m6 + e * b6) * x - (m7 + e * b7) * y;
			const float z = 1 / (c > 0.05f ? c : 0.05f);
			const float p = (((m0 + e * b0) * x + (m1 + e * b1) * y - (m2 + e * b2)) * z - l) * iw;
			const float q = (u - ((m3 + e * b3) * x + (m4 + e * b4) * y - (m5 + e * b5)) * z) * ih;
			const float pl = p < u0 ? u0 : p, ql = q < v0 ? v0 : q;
			const float pc = pl > u1 ? u1 : pl, qc = ql > v1 ? v1 : ql;
			const float us = su[i], vs = sv[i]; // (read whether they are taken or not: no branch)
			ou[i] = hu[i] ? us : pc;
			ov[i] = hv[i] ? vs : qc;
		}
	}
}

//! Every vertex's places in the frame's buffer, the head turned since the frame. rows: the rotation (row-major) for each of the grid's rows, which are lit one after
//! the other. The cuts between them take the first row's and the last one's in proportion: over the 4 degrees of a quick turn that is half a
//! pixel from the rows' own
static inline void
q1_soa_turn(const struct q1_split *s, const float (*rows)[9], const float tan[4], const float half[2], struct q1_soa *o)
{
	for (int j = 0; j <= Q1_SPLIT_GRID; j++) { // (each up to three into the next one's, which comes after, and the last into the padding)
		q1_soa_turn_some(s, o, s->start[j], s->start[j + 1], rows[j], NULL, tan, half);
	}
	float mid[9], by[9]; // (y is 0 at the panel's middle, 1 at its last row)
	for (int k = 0; k < 9; k++) {
		mid[k] = 0.5f * (rows[0][k] + rows[Q1_SPLIT_GRID][k]), by[k] = 0.5f * (rows[Q1_SPLIT_GRID][k] - rows[0][k]);
	}
	if (s->n > s->cuts) {
		q1_soa_turn_some(s, o, s->cuts, s->n, mid, by, tan, half);
	}
	q1_soa_extremes(o, s->n);
}

//! Of each vertex: bit 12 when its three places are 3 pixels or more inside of the frame's buffer (q1_cover_grid)
static inline void
q1_soa_well_in(const struct q1_soa *restrict f, uint16_t *restrict mask, int n)
{
	const float a = 0.002f, b = 1 - a;
	n &= ~3;
	for (int i = 0; i < n; i++) {
		const uint32_t in = (f->u0[i] >= a) & (f->u1[i] <= b) & (f->v0[i] >= a) & (f->v1[i] <= b);
		mask[i] = (uint16_t)(in << 12);
	}
}

//! The n vertices from `at` as the shaders take them: x, y, then u, v of red, green and blue. Straight into the vertex buffer, one after the other and in whole registers: its
//! memory is write-combined, and takes single values one by one, 0.5 ms a mesh (2026-12-24)
static inline void
q1_soa_store(const struct q1_split *restrict s, const struct q1_soa *restrict p, float *restrict out, int at, int n)
{
	n &= ~3;
#ifdef __aarch64__
	for (int i = at; i < at + n; i += 4) {
		const float32x4x2_t a = vzipq_f32(vld1q_f32(s->x + i), vld1q_f32(s->y + i)), r = vzipq_f32(vld1q_f32(p->u[0] + i), vld1q_f32(p->v[0] + i));
		const float32x4x2_t g = vzipq_f32(vld1q_f32(p->u[1] + i), vld1q_f32(p->v[1] + i)), b = vzipq_f32(vld1q_f32(p->u[2] + i), vld1q_f32(p->v[2] + i));
		float *o = out + 8 * i;
		for (int k = 0; k < 2; k++) { // two vertices: x y ur vr, ug vg ub vb, each
			const float64x2_t xy = vreinterpretq_f64_f32(a.val[k]), ur = vreinterpretq_f64_f32(r.val[k]);
			const float64x2_t ug = vreinterpretq_f64_f32(g.val[k]), ub = vreinterpretq_f64_f32(b.val[k]);
			vst1q_f32(o + 16 * k, vreinterpretq_f32_f64(vzip1q_f64(xy, ur)));
			vst1q_f32(o + 16 * k + 4, vreinterpretq_f32_f64(vzip1q_f64(ug, ub)));
			vst1q_f32(o + 16 * k + 8, vreinterpretq_f32_f64(vzip2q_f64(xy, ur)));
			vst1q_f32(o + 16 * k + 12, vreinterpretq_f32_f64(vzip2q_f64(ug, ub)));
		}
	}
#else
	for (int i = at; i < at + n; i++) {
		float *o = out + 8 * i;
		o[0] = s->x[i], o[1] = s->y[i];
		for (int k = 0; k < 3; k++) {
			o[2 + 2 * k] = p->u[k][i], o[3 + 2 * k] = p->v[k][i];
		}
	}
#endif
}

//! What a head turn uncovers beyond the picture takes its edge, as far as q1_warp_picture_reach says for the furthest of the places `o` that show a part of
//! the frame (`f`): q1_warp_picture_fill for each. The vertices around the frame too: a cell across the frame's border is cut there by the
//! frame's own texture, black and opaque beyond its edge; with those left where they were, the picture ended a cell too soon
static inline void
q1_soa_fill(const struct q1d_stream_half *sh, const struct q1_soa *restrict f, struct q1_soa *restrict o, int n)
{
	const float t = 1.0f / 1024; // a texel of a view: 1024 rows
	n &= ~3;
	float a[2], b[2], per[2], size[2]; // the edges, the lesser first, and views by what the places are measured in
	for (int c = 0; c < 2; c++) {
		const float from = sh->uv[c], d = sh->uv[c + 2] - from;
		size[c] = fabsf(d), per[c] = 1.0f / (size[c] > 1e-6f ? size[c] : 1e-6f);
		a[c] = from + d * (d > 0 ? t : 1.0f - t), b[c] = from + d * (d > 0 ? 1.0f - t : t);
	}
	float far = 0;
	for (int k = 0; k < 3; k++) {
		const float *restrict fu = f->u[k], *restrict fv = f->v[k], *restrict pu = o->u[k], *restrict pv = o->v[k];
		for (int i = 0; i < n; i++) {
			const int in = (fu[i] >= 0.0f) & (fu[i] <= 1.0f) & (fv[i] >= 0.0f) & (fv[i] <= 1.0f);
			const float ul = a[0] - pu[i], ur = pu[i] - b[0], vl = a[1] - pv[i], vr = pv[i] - b[1];
			const float du = (ul > ur ? ul : ur) * per[0], dv = (vl > vr ? vl : vr) * per[1], d = in ? (du > dv ? du : dv) : 0;
			far = d > far ? d : far;
		}
	}
	const float reach = q1_warp_picture_reach(far - t), ru = reach * size[0], rv = reach * size[1];
	for (int k = 0; k < 3; k++) {
		float *restrict pu = o->u[k], *restrict pv = o->v[k];
		for (int i = 0; i < n; i++) {
			const float x = pu[i], y = pv[i];
			const int in = x > -9.0f;
			// (what is left of the way beyond the reach)
			const float ul = a[0] - x - ru, ur = x - b[0] - ru, vl = a[1] - y - rv, vr = y - b[1] - rv;
			const float u = x < a[0] ? a[0] - (ul > 0 ? ul : 0) : x > b[0] ? b[0] + (ur > 0 ? ur : 0) : x;
			const float v = y < a[1] ? a[1] - (vl > 0 ? vl : 0) : y > b[1] ? b[1] + (vr > 0 ? vr : 0) : y;
			pu[i] = in ? u : x;
			pv[i] = in ? v : y;
		}
	}
}

//! The places `f` of the frame's buffer through the picture's re-projection (q1d_stream_half's h and uv). Behind the eye: -10.
//! fill: see q1_soa_fill
static inline void
q1_soa_picture(const struct q1d_stream_half *sh, const struct q1_soa *restrict f, struct q1_soa *restrict o, bool fill, int n)
{
	const float *m = sh->h;
	const float su = sh->uv[2] - sh->uv[0], sv = sh->uv[3] - sh->uv[1], ou = sh->uv[0], ov = sh->uv[1];
	const float m0 = m[0], m1 = m[1], m2 = m[2], m3 = m[3], m4 = m[4], m5 = m[5], m6 = m[6], m7 = m[7], m8 = m[8];
	n &= ~3;
	for (int k = 0; k < 3; k++) {
		const float *restrict fu = f->u[k], *restrict fv = f->v[k];
		float *restrict pu = o->u[k], *restrict pv = o->v[k];
		for (int i = 0; i < n; i++) {
			const float x = 2.0f * fu[i] - 1.0f, y = 1.0f - 2.0f * fv[i];
			const float cx = x * m0 + y * m3 + m6, cy = x * m1 + y * m4 + m7, cw = x * m2 + y * m5 + m8;
			const int seen = (fu[i] > -5.0f) & (cw > 1e-6f);
			const float iw = 0.5f / (seen ? cw : 1.0f);
			const float a = ou + su * (0.5f + cx * iw), b = ov + sv * (0.5f - cy * iw);
			pu[i] = seen ? a : -10.0f;
			pv[i] = seen ? b : -10.0f;
		}
	}
	if (fill) {
		q1_soa_fill(sh, f, o, n);
	}
	q1_soa_extremes(o, n);
}

//! atan2f to 1e-6
static inline float
q1_atan2(float y, float x)
{
	const float ax = fabsf(x), ay = fabsf(y), hi = ax > ay ? ax : ay, lo = ax > ay ? ay : ax;
	const float a = lo / (hi > 1e-20f ? hi : 1e-20f), s = a * a;
	float r = 0.0028662257f;
	r = r * s - 0.0161657367f;
	r = r * s + 0.0429096138f;
	r = r * s - 0.0752896400f;
	r = r * s + 0.1065626393f;
	r = r * s - 0.1420889944f;
	r = r * s + 0.1999355085f;
	r = r * s - 0.3333314528f;
	r = r * s * a + a;
	r = ay > ax ? 1.57079632679f - r : r;
	r = x < 0 ? 3.14159265359f - r : r;
	return y < 0 ? -r : r;
}

//! In place, 0 for what is under 0. (sqrtf may set errno, and one in a loop kept the compiler from making NEON of all of it)
static inline void
q1_soa_sqrt(float *g, int n)
{
	int i = 0;
#ifdef __aarch64__
	for (; i + 4 <= n; i += 4) {
		vst1q_f32(g + i, vsqrtq_f32(vmaxq_f32(vld1q_f32(g + i), vdupq_n_f32(0))));
	}
#endif
	for (; i < n; i++) {
		g[i] = g[i] > 0 ? sqrtf(g[i]) : 0;
	}
}

//! The rows of the grid's vertices that a cell showing some of a panel has corners in (q1_page_mask of each vertex): from *first, as many as
//! returned
static inline int
q1_soa_rows(const struct q1_split *s, const uint8_t *mask, int *first)
{
	int lo = Q1_SPLIT_GRID + 1, hi = -1;
	uint32_t before = 0xc; // whether all of the row before lies above the panel's rectangle, or all below
	for (int j = 0; j <= Q1_SPLIT_GRID; j++) {
		uint32_t beyond = 0xc;
		for (int i = s->start[j]; i < s->start[j + 1]; i++) {
			beyond &= mask[i];
		}
		if (j > 0 && (beyond & before) == 0) {
			lo = j - 1 < lo ? j - 1 : lo;
			hi = j;
		}
		before = beyond;
	}
	*first = hi < 0 ? 0 : lo;
	return hi < 0 ? 0 : hi + 1 - lo;
}

//! The first and the last of the cuts' vertices that a piece showing some of the panel has. False: none does
static inline bool
q1_soa_pieces(const struct q1_split *s, const uint8_t *mask, int *first, int *last)
{
	int lo = s->n, hi = -1;
	for (uint32_t i = s->whole; i < s->count; i += 6) {
		const uint16_t *q = s->idx + i;
		if (mask[q[0]] & mask[q[1]] & mask[q[2]] & mask[q[4]] & 0xf) {
			continue;
		}
		for (int k = 0; k < 5; k++) {
			lo = q[k] >= s->grid && q[k] < lo ? q[k] : lo, hi = q[k] >= s->grid && q[k] > hi ? q[k] : hi;
		}
	}
	*first = lo, *last = hi;
	return hi >= 0;
}

//! The places `f` of the frame's buffer on a panel (q1_page_uv), of n vertices from `at`. Where the ray does not meet it: anything
static inline void
q1_soa_page(const struct q1d_page_half *p, const struct q1_soa *restrict f, struct q1_soa *restrict o, int at, int n)
{
	const float oz = p->o[2] - p->radius, cc = p->o[0] * p->o[0] + oz * oz - p->radius * p->radius;
	const float ox = p->o[0], oy = p->o[1], s0 = p->s[0], s1 = p->s[1], t0 = p->t[0], t1 = p->t[1];
	const struct q1d_page_half q = *p;
	n &= ~3;
	for (int k = 0; k < 3; k++) {
		const float *restrict fu = f->u[k] + at, *restrict fv = f->v[k] + at;
		float *restrict pu = o->u[k] + at, *restrict pv = o->v[k] + at;
		if (p->radius > 0) {
			float g[Q1_SOA_N];
			for (int i = 0; i < n; i++) {
				const float x = 2.0f * fu[i] - 1.0f, y = 1.0f - 2.0f * fv[i];
				const float dx = q.d[0][0] * x + q.d[1][0] * y + q.d[2][0], dz = q.d[0][2] * x + q.d[1][2] * y + q.d[2][2];
				const float a = dx * dx + dz * dz + 1e-12f, b = ox * dx + oz * dz;
				g[i] = b * b - a * cc;
			}
			q1_soa_sqrt(g, n);
			for (int i = 0; i < n; i++) {
				const float x = 2.0f * fu[i] - 1.0f, y = 1.0f - 2.0f * fv[i];
				const float dx = q.d[0][0] * x + q.d[1][0] * y + q.d[2][0], dy = q.d[0][1] * x + q.d[1][1] * y + q.d[2][1];
				const float dz = q.d[0][2] * x + q.d[1][2] * y + q.d[2][2];
				const float a = dx * dx + dz * dz + 1e-12f, b = ox * dx + oz * dz;
				const float t = (g[i] - b) / a;
				pu[i] = s0 + s1 * q1_atan2(ox + t * dx, -(oz + t * dz));
				pv[i] = t0 + t1 * (oy + t * dy);
			}
		} else {
			for (int i = 0; i < n; i++) {
				const float x = 2.0f * fu[i] - 1.0f, y = 1.0f - 2.0f * fv[i];
				const float dx = q.d[0][0] * x + q.d[1][0] * y + q.d[2][0], dy = q.d[0][1] * x + q.d[1][1] * y + q.d[2][1];
				const float dz = q.d[0][2] * x + q.d[1][2] * y + q.d[2][2];
				const float t = -q.o[2] / (fabsf(dz) > 1e-6f ? dz : 1e-6f);
				pu[i] = s0 + s1 * (ox + t * dx);
				pv[i] = t0 + t1 * (oy + t * dy);
			}
		}
	}
}

//! How many texels of a panel's texture (w x h) there are for each pixel of the panels, in the cells wholly in it: from its coordinates `o`
//! at the vertices (q1_soa_page) of the grid's `rows` rows from `from` on. A cell is `pixels` large. 0: no such cell
static inline float
q1_soa_density(const struct q1_split *s, const struct q1_soa *o, const uint8_t *mask, int from, int rows, float w, float h, float pixels)
{
	const float *restrict u = o->u[1], *restrict v = o->v[1];
	float sum = 0;
	int n = 0;
	for (uint32_t c = s->cells[from]; rows > 1 && c < s->cells[from + rows - 1]; c += 6) {
		const int a = s->idx[c], b = s->idx[c + 1], d = s->idx[c + 2], e = s->idx[c + 4];
		if (mask[a] & mask[b] & mask[d] & mask[e] & 0x10) {
			sum += fabsf((u[b] - u[a]) * (v[d] - v[a]) - (u[d] - u[a]) * (v[b] - v[a]));
			n++;
		}
	}
	return n > 0 ? sqrtf(sum * w * h / ((float)n * pixels)) : 0;
}

//! q1_page_mask of each vertex
static inline void
q1_soa_page_mask(const struct q1_soa *restrict f, const float r[4], float w, float h, uint8_t *restrict mask, int n)
{
	const float *restrict u0 = f->u0, *restrict u1 = f->u1, *restrict v0 = f->v0, *restrict v1 = f->v1;
	const float a = r[0], b = r[1], d = r[2], e = r[3], jx = Q1_PAGE_JOIN / w, jy = Q1_PAGE_JOIN / h;
	const float ia = a + jx, ib = b + jy, id = d - jx, ie = e - jy;
	n &= ~3;
	for (int i = 0; i < n; i++) {
		const uint32_t in = (u0[i] >= ia) & (u1[i] <= id) & (v0[i] >= ib) & (v1[i] <= ie);
		mask[i] = (uint8_t)((u1[i] <= a ? 1u : 0u) | (u0[i] >= d ? 2u : 0u) | (v1[i] <= b ? 4u : 0u) | (v0[i] >= e ? 8u : 0u) |
		                    (in ? 16u : 0u));
	}
}

//! Of each vertex of the picture's places `f`: bit 0 when the three channels are inside its view, bits 1-4 when they all lie left of its
//! inset, right of it, above, below (warp_split_inner)
static inline void
q1_soa_inner(const struct q1_soa *restrict f, const struct q1d_stream_half *sh, uint8_t *restrict mask, int n)
{
	const float *restrict u0 = f->u0, *restrict u1 = f->u1, *restrict v0 = f->v0, *restrict v1 = f->v1;
	const float a = sh->inside[0] - sh->inside[2], d = sh->inside[0] + sh->inside[2], b = sh->inside[1] - sh->inside[3],
	            e = sh->inside[1] + sh->inside[3];
	const float p0 = sh->place[0], p1 = sh->place[1], p2 = sh->place[2], p3 = sh->place[3];
	// inside of where the inset blends (it is alone up to 80 % of its half size: inset_w in quest1_compose_spv.h), a little less
	const float mu = (p0 + p2) * 0.5f, mv = (p1 + p3) * 0.5f, hu = (p2 - p0) * 0.399f, hv = (p3 - p1) * 0.399f;
	const float c0 = mu - hu, c1 = mv - hv, c2 = mu + hu, c3 = mv + hv;
	n &= ~3;
	for (int i = 0; i < n; i++) {
		const uint32_t core = (u0[i] > c0) & (u1[i] < c2) & (v0[i] > c1) & (v1[i] < c3);
		const uint32_t in = (u0[i] > a) & (u1[i] < d) & (v0[i] > b) & (v1[i] < e);
		mask[i] = (uint8_t)((in ? 1u : 0u) | (u1[i] <= p0 ? 2u : 0u) | (u0[i] >= p2 ? 4u : 0u) | (v1[i] <= p1 ? 8u : 0u) |
		                    (v0[i] >= p3 ? 16u : 0u) | (core ? 32u : 0u));
	}
}

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC pop_options
#endif
