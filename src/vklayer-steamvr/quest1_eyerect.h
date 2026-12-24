// quest1_eyerect.h: the part of an eye's buffer that a frame of vrcompositor's clears, draws and stores, when it holds only what lies over
// a picture that Monado puts under it (quest1_eyerect.c; docs/performance.md, 2026-12-24). No Vulkan in here: test_eyerect.c.
#pragma once

#include "quest1_hud_rect.h"

#include <stdbool.h>

//! What a buffer may hold: nothing but transparent black outside of `drawn`. Not `known`: anything.
struct qer_buf
{
	struct qhr drawn;
	bool known;
};

//! What the draws of an eye covered, in the frame being recorded and in the two before it
struct qer_eye
{
	struct qhr now, last, before;
	bool now_known, last_known, before_known;
};

//! A bit more than the last frame's, for a hand that shakes
#define QER_GROW 32
//! Of an eye: with more than this there is little to win
#define QER_MOST 0.85f

//! How far an edge at `last` may be in this frame: it goes on as it went from `before`, twice as far, outwards only (`dir`: -1 or 1)
static inline int qer_edge(int last, int before, int dir)
{
	const int step = (last - before) * dir;
	return last + dir * (QER_GROW + (step > 0 ? 2 * step : 0));
}

//! The eye's first pass of a frame: the area it clears and stores, in 32s. All of what the buffer still holds is in it, and most likely all
//! that will be drawn: what is not makes it the whole eye (quest1_eyerect.c). `f` and `b` are made ready for the frame's draws.
static inline struct qhr qer_start(struct qer_eye *f, struct qer_buf *b, int w, int h)
{
	const struct qhr whole = {0, 0, w, h};
	f->before = f->last, f->before_known = f->last_known;
	f->last = f->now, f->last_known = f->now_known;
	struct qhr a = whole;
	if (f->last_known && b->known) {
		struct qhr l = f->last;
		if (!qhr_none(l)) {
			const struct qhr o = f->before_known && !qhr_none(f->before) ? f->before : l;
			l = (struct qhr){qer_edge(l.x0, o.x0, -1), qer_edge(l.y0, o.y0, -1), qer_edge(l.x1, o.x1, 1), qer_edge(l.y1, o.y1, 1)};
		}
		a = qhr_union(l, b->drawn);
		if (qhr_none(a)) // (a pass needs an area)
			a = (struct qhr){0, 0, 32, 32};
		a.x0 = qhr_clamp(a.x0, 0, w) / 32 * 32;
		a.y0 = qhr_clamp(a.y0, 0, h) / 32 * 32;
		a.x1 = qhr_clamp((qhr_clamp(a.x1, 0, w) + 31) / 32 * 32, 0, w);
		a.y1 = qhr_clamp((qhr_clamp(a.y1, 0, h) + 31) / 32 * 32, 0, h);
		if ((float)(a.x1 - a.x0) * (float)(a.y1 - a.y0) > QER_MOST * (float)w * (float)h)
			a = whole;
	}
	f->now = b->drawn = (struct qhr){0, 0, 0, 0};
	f->now_known = b->known = true;
	return a;
}

//! A draw at `r` (NULL: its place is not known) in a pass over `area`: false when it does not fit in it
static inline bool qer_draw(struct qer_eye *f, struct qer_buf *b, const struct qhr *r, struct qhr area, int w, int h)
{
	if (!r) {
		f->now_known = b->known = false;
		return area.x0 <= 0 && area.y0 <= 0 && area.x1 >= w && area.y1 >= h;
	}
	f->now = qhr_union(f->now, *r);
	b->drawn = qhr_union(b->drawn, *r);
	return qhr_none(*r) || (r->x0 >= area.x0 && r->y0 >= area.y0 && r->x1 <= area.x1 && r->y1 <= area.y1);
}

//! What is left of a w x h eye around `a`, for its depth to be cleared: at most four rectangles
static inline unsigned qer_around(struct qhr a, int w, int h, struct qhr out[4])
{
	const struct qhr all[4] = {{0, 0, w, a.y0}, {0, a.y1, w, h}, {0, a.y0, a.x0, a.y1}, {a.x1, a.y0, w, a.y1}};
	unsigned n = 0;
	for (int i = 0; i < 4; i++)
		if (!qhr_none(all[i]))
			out[n++] = all[i];
	return n;
}
