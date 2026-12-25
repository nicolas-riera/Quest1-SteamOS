// quest1_webcopy.h: what of a page of SteamVR's web helper is copied, and in which pieces (quest1_webcopy.c).
// No Vulkan in here: test_webcopy.c checks it on the PC (tests/test_native.py).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define Q1_WEB_RECTS 4      //!< places that changed kept apart, for each texture the page is copied into
#define Q1_WEB_ALIGN 16     //!< pixels: whole blocks of the texture's compression
#define Q1_WEB_PIECE 660000 //!< pixels at most in one piece: 0.7 ms of the GPU (4.09 ms for a page of 1860x2048, 2026-12-24)

struct q1_web_rect
{
	int32_t x0, y0, x1, y1; //!< x1, y1: the first column and row outside
};

struct q1_web_damage
{
	uint32_t n;
	struct q1_web_rect r[Q1_WEB_RECTS];
};

static inline int64_t q1_web_area(struct q1_web_rect r)
{
	return (int64_t)(r.x1 - r.x0) * (r.y1 - r.y0);
}

static inline struct q1_web_rect q1_web_union(struct q1_web_rect a, struct q1_web_rect b)
{
	return (struct q1_web_rect){a.x0 < b.x0 ? a.x0 : b.x0, a.y0 < b.y0 ? a.y0 : b.y0, a.x1 > b.x1 ? a.x1 : b.x1,
	                            a.y1 > b.y1 ? a.y1 : b.y1};
}

static inline bool q1_web_meet(struct q1_web_rect a, struct q1_web_rect b)
{
	return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1;
}

//! The pixels that one rectangle in the place of two copies for nothing.
static inline int64_t q1_web_waste(struct q1_web_rect a, struct q1_web_rect b)
{
	return q1_web_area(q1_web_union(a, b)) - q1_web_area(a) - q1_web_area(b);
}

//! `r` changed too. Two that lie over each other, or side by side, become one, and the two nearest when there are too many.
static inline void q1_web_add(struct q1_web_damage *d, struct q1_web_rect r)
{
	if (r.x1 <= r.x0 || r.y1 <= r.y0)
		return;
	for (;;) {
		uint32_t best = d->n;
		int64_t least = 0;
		for (uint32_t i = 0; i < d->n; i++) {
			const int64_t w = q1_web_meet(d->r[i], r) ? 0 : q1_web_waste(d->r[i], r);
			if (best == d->n ? w <= 0 || d->n == Q1_WEB_RECTS : w < least)
				best = i, least = w;
		}
		if (best == d->n)
			break;
		r = q1_web_union(d->r[best], r); // (it may now lie over another: once more)
		d->r[best] = d->r[--d->n];
	}
	d->r[d->n++] = r;
}

static inline void q1_web_add_all(struct q1_web_damage *d, const struct q1_web_damage *more)
{
	for (uint32_t i = 0; i < more->n; i++)
		q1_web_add(d, more->r[i]);
}

//! The pieces a w x h page's changes are copied in, at most `most`: whole blocks, none larger than Q1_WEB_PIECE. 0: too many of them.
static inline uint32_t q1_web_pieces(const struct q1_web_damage *d, int32_t w, int32_t h, struct q1_web_rect *out, uint32_t most)
{
	const int32_t a = Q1_WEB_ALIGN;
	struct q1_web_damage whole = {0}; // in whole blocks first: two apart may share one then
	for (uint32_t i = 0; i < d->n; i++) {
		struct q1_web_rect r = d->r[i];
		r = (struct q1_web_rect){(r.x0 < 0 ? 0 : r.x0) / a * a, (r.y0 < 0 ? 0 : r.y0) / a * a, (r.x1 + a - 1) / a * a, (r.y1 + a - 1) / a * a};
		r.x1 = r.x1 < w ? r.x1 : w;
		r.y1 = r.y1 < h ? r.y1 : h;
		q1_web_add(&whole, r);
	}
	uint32_t n = 0;
	for (uint32_t i = 0; i < whole.n; i++) {
		const struct q1_web_rect r = whole.r[i];
		int32_t rows = Q1_WEB_PIECE / (r.x1 - r.x0) / a * a;
		rows = rows < a ? a : rows;
		for (int32_t y = r.y0; y < r.y1; y += rows) {
			if (n == most)
				return 0;
			out[n++] = (struct q1_web_rect){r.x0, y, r.x1, y + rows < r.y1 ? y + rows : r.y1};
		}
	}
	return n;
}
