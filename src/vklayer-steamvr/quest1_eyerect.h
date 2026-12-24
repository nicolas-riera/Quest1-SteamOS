// quest1_eyerect.h: the parts of an eye's buffer that a frame of vrcompositor's clears, when it holds only what lies over a picture that
// Monado puts under it (quest1_eyerect.c; docs/performance.md, 2026-12-24). No Vulkan in here: test_eyerect.c.
#pragma once

#include "quest1_hud_rect.h"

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

//! ... those of r but not those wholly in `hole` (nothing is drawn there), added to c
static inline void qer_add_around(struct qer_cells *c, struct qhr r, struct qhr hole, int w, int h)
{
	struct qer_cells all = qer_none(), in = qer_none();
	qer_add(&all, r, w, h);
	const struct qhr k = {(qhr_clamp(hole.x0, 0, w) + 31) / 32 * 32, (qhr_clamp(hole.y0, 0, h) + 31) / 32 * 32,
	                      qhr_clamp(hole.x1, 0, w) / 32 * 32, qhr_clamp(hole.y1, 0, h) / 32 * 32};
	qer_add(&in, k, w, h);
	for (int y = 0; y < QER_ROWS; y++)
		c->row[y] |= all.row[y] & ~in.row[y];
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

//! What a buffer holds: nothing but transparent black outside of `held`. Not `known`: anything.
struct qer_buf
{
	struct qer_cells held;  //!< drawn into, since they were last cleared
	struct qer_cells depth; //!< cleared in this frame: the others' depth is an older frame's
	bool known;
};
