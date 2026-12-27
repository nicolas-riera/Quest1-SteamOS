// quest1_eyerect.h: the parts of an eye's buffer that a frame of vrcompositor's clears, when it holds only what lies over a picture that
// Monado puts under it (quest1_eyerect.c; docs/performance.md, 2026-12-24). No Vulkan in here: test_eyerect.c.
#pragma once

#include "quest1_hud_rect.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

//! An eye in cells of 32 x 32 pixels, a bit each: up to 2048 x 2048
#define QER_ROWS 64
struct qer_cells
{
	uint64_t row[QER_ROWS];
};

static inline struct qer_cells qer_none(void)
{
	return (struct qer_cells){{0}};
}

//! The cells that the pixels r of a w x h eye lie in, added to c
static inline void qer_add(struct qer_cells *c, struct qhr r, int w, int h)
{
	const int x0 = qhr_clamp(r.x0, 0, w), y0 = qhr_clamp(r.y0, 0, h), x1 = qhr_clamp(r.x1, 0, w), y1 = qhr_clamp(r.y1, 0, h);
	if (x1 <= x0 || y1 <= y0)
		return;
	const int a = x0 / 32, n = (x1 + 31) / 32 - a;
	const uint64_t bits = (n >= 64 ? ~0ull : (1ull << n) - 1) << a;
	for (int y = y0 / 32; y < (y1 + 31) / 32; y++)
		c->row[y] |= bits;
}

//! c without the cells wholly in `hole`: nothing is drawn there
static inline void qer_out_of(struct qer_cells *c, struct qhr hole, int w, int h)
{
	struct qer_cells in = qer_none();
	const struct qhr k = {(qhr_clamp(hole.x0, 0, w) + 31) / 32 * 32, (qhr_clamp(hole.y0, 0, h) + 31) / 32 * 32,
	                      qhr_clamp(hole.x1, 0, w) / 32 * 32, qhr_clamp(hole.y1, 0, h) / 32 * 32};
	qer_add(&in, k, w, h);
	for (int y = 0; y < QER_ROWS; y++)
		c->row[y] &= ~in.row[y];
}

//! The cells that the outline of n segments s (x0, y0, x1, y1, in pixels) goes round, and what is within `m` pixels of it, added to c. The
//! outline is that of a convex shape: in each row it reaches as far as its segments do. A laser across the view is a line of cells, its box a
//! quarter of the eye (2026-12-24).
static inline void qer_add_outline(struct qer_cells *c, const float (*s)[4], unsigned n, float m, int w, int h)
{
	float x0[QER_ROWS], x1[QER_ROWS];
	int top = QER_ROWS, end = -1;
	for (int y = 0; y < QER_ROWS; y++)
		x0[y] = 1e9f, x1[y] = -1e9f;
	for (unsigned k = 0; k < n; k++) {
		const bool down = s[k][1] <= s[k][3];
		const float ax = s[k][down ? 0 : 2], ay = s[k][down ? 1 : 3], bx = s[k][down ? 2 : 0], by = s[k][down ? 3 : 1];
		if (!(ay - m < (float)h) || !(by + m > 0) || !(fabsf(ax) < 1e7f) || !(fabsf(bx) < 1e7f) || !(fabsf(ay) < 1e7f) || !(fabsf(by) < 1e7f))
			continue;
		const int r0 = ay - m > 0 ? (int)(ay - m) / 32 : 0, r1 = by + m < (float)h ? (int)(by + m) / 32 : (h - 1) / 32;
		const float slope = by - ay > 1e-3f ? (bx - ax) / (by - ay) : 0;
		for (int y = r0; y <= r1 && y < QER_ROWS; y++) {
			const float u = fminf(fmaxf((float)(y * 32) - m, ay), by), v = fminf(fmaxf((float)(y * 32 + 32) + m, ay), by);
			float p = ax + slope * (u - ay), q = ax + slope * (v - ay);
			if (!(by - ay > 1e-3f))
				p = ax, q = bx;
			x0[y] = fminf(x0[y], fminf(p, q)), x1[y] = fmaxf(x1[y], fmaxf(p, q));
			top = y < top ? y : top, end = y > end ? y : end;
		}
	}
	for (int y = top; y <= end; y++) {
		const float a = fmaxf(x0[y] - m, 0), b = fminf(x1[y] + m, (float)w);
		if (b > a)
			qer_add(c, (struct qhr){(int)a, y * 32, (int)b + 1, y * 32 + 1}, w, h);
	}
}

//! c without the cells of `less`. False: none is left
static inline bool qer_sub(struct qer_cells *c, const struct qer_cells *less)
{
	uint64_t any = 0;
	for (int y = 0; y < QER_ROWS; y++)
		any |= c->row[y] &= ~less->row[y];
	return any != 0;
}

static inline void qer_or(struct qer_cells *c, const struct qer_cells *more)
{
	for (int y = 0; y < QER_ROWS; y++)
		c->row[y] |= more->row[y];
}

static inline unsigned qer_count(const struct qer_cells *c)
{
	unsigned n = 0;
	for (int y = 0; y < QER_ROWS; y++)
		n += (unsigned)__builtin_popcountll(c->row[y]);
	return n;
}

//! Takes cells out of c as rectangles of pixels, at most `max` of them (more: once again, until it gives none), none over another
static inline unsigned qer_take(struct qer_cells *c, int w, int h, struct qhr *out, unsigned max)
{
	unsigned n = 0;
	for (int y = 0; y < QER_ROWS && n < max; y++) {
		while (c->row[y] && n < max) {
			const int a = __builtin_ctzll(c->row[y]);
			const uint64_t rest = ~(c->row[y] >> a);
			const int len = rest ? __builtin_ctzll(rest) : 64;
			const uint64_t bits = (len >= 64 ? ~0ull : (1ull << len) - 1) << a;
			int e = y;
			while (e < QER_ROWS && (c->row[e] & bits) == bits)
				c->row[e++] &= ~bits;
			out[n++] = (struct qhr){a * 32, y * 32, qhr_clamp((a + len) * 32, 0, w), qhr_clamp(e * 32, 0, h)};
		}
	}
	return n;
}

//! c and the cells next to it: what is drawn has moved a little since
static inline struct qer_cells qer_grown(const struct qer_cells *c, int w, int h)
{
	struct qer_cells g = qer_none(), eye = qer_none();
	for (int y = 0; y < QER_ROWS; y++) {
		const uint64_t r = c->row[y], wide = r | r << 1 | r >> 1;
		g.row[y] |= wide;
		if (y > 0)
			g.row[y - 1] |= wide;
		if (y + 1 < QER_ROWS)
			g.row[y + 1] |= wide;
	}
	qer_add(&eye, (struct qhr){0, 0, w, h}, w, h);
	for (int y = 0; y < QER_ROWS; y++)
		g.row[y] &= eye.row[y];
	return g;
}

//! c as QER_FEW rectangles of pixels at most, which may hold more than c does and lie over one another: for a clear before anything is drawn.
//! Each costs the CPU more than the pixels too many cost the GPU (2026-12-24: as exact rectangles, and the depth again before each
//! draw, vkCmdClearAttachments took 15 % of vrcompositor's render thread, 1.2 ms a frame).
#define QER_FEW 6
static inline unsigned qer_few(struct qer_cells c, int w, int h, struct qhr out[QER_FEW])
{
	struct qhr r[24];
	unsigned n = 0;
	for (unsigned got; (got = qer_take(&c, w, h, r + n, 24 - n)) > 0;) {
		n += got;
		const unsigned most = qer_count(&c) ? 12 : QER_FEW; // (more to come: room for it)
		while (n > most) {
			unsigned a = 0, b = 1;
			int64_t least = INT64_MAX;
			for (unsigned i = 0; i < n; i++)
				for (unsigned j = i + 1; j < n; j++) {
					const struct qhr u = qhr_union(r[i], r[j]);
					const int64_t more = (int64_t)(u.x1 - u.x0) * (u.y1 - u.y0) - (int64_t)(r[i].x1 - r[i].x0) * (r[i].y1 - r[i].y0) -
					                     (int64_t)(r[j].x1 - r[j].x0) * (r[j].y1 - r[j].y0);
					if (more < least)
						least = more, a = i, b = j;
				}
			r[a] = qhr_union(r[a], r[b]);
			r[b] = r[--n];
		}
	}
	memcpy(out, r, n * sizeof(r[0]));
	return n;
}

//! The colour that vrcompositor clears an eye to, made transparent black: what the parts of it are cleared to. Returns the alpha it had. Over a
//! stream SteamVR darkens the PC's picture behind its menu that way, by an alpha of about a half: cleared so once and in parts afterwards, the
//! buffer kept it in some cells, the others had none and Monado took them for empty: dark blocks at the picture's edge and around the
//! inset, that came and went with the menu (2026-12-24 to 26, docs/streaming.md). The veil goes into the picture's copy (quest1_veil.h).
static inline float qer_clear_to_nothing(float c[4])
{
	const float veil = c[3];
	memset(c, 0, 4 * sizeof(c[0]));
	return veil;
}

//! What a buffer holds: nothing but transparent black outside of `held`. Not `known`: anything.
struct qer_buf
{
	struct qer_cells held;  //!< drawn into, since they were last cleared
	struct qer_cells depth; //!< cleared in this frame: the others' depth is an older frame's
	bool known;
};
