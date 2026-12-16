// quest1_hud_rect.h: which part of a head-locked overlays' buffer a quad's render pass covers, and what it clears
// first (quest1_hud.c; test_hud_rect.c). No Vulkan here: tested off the headset.
//
// Why (2026-12-16, issue #101): each pass covered the whole 1500x1664 buffer, loaded, cleared and stored, for Remote
// Play's watching icon of ~60 pixels, then the eye's own pass was loaded and stored again: vrcompositor's GPU time went
// from 1.2 to 3.9 ms a frame for the whole of a spectator session, the dashboard closed.
//
// What holds: outside `dirty` a buffer is transparent (once cleared whole, the first time). A frame's first quad
// clears what the last frame left and its own place, the next ones only add to it.
#pragma once
#include <stdbool.h>

struct qhr
{
	int x0, y0, x1, y1; //!< pixels, x1 and y1 excluded; x1 <= x0: nothing
};

static inline bool qhr_none(struct qhr a) { return a.x1 <= a.x0 || a.y1 <= a.y0; }

static inline struct qhr qhr_union(struct qhr a, struct qhr b)
{
	if (qhr_none(a))
		return b;
	if (qhr_none(b))
		return a;
	return (struct qhr){a.x0 < b.x0 ? a.x0 : b.x0, a.y0 < b.y0 ? a.y0 : b.y0, a.x1 > b.x1 ? a.x1 : b.x1,
	                    a.y1 > b.y1 ? a.y1 : b.y1};
}

static inline int qhr_clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

//! The pixels of a quad at rect (u0, v0, u1, v1) of a w x h buffer, 1 % more on each side (as Monado reads around it),
//! out to multiples of 32 (the GPU's tiles)
static inline struct qhr qhr_quad(const float rect[4], int w, int h)
{
	float p[4] = {(rect[0] - 0.01f) * w, (rect[1] - 0.01f) * h, (rect[2] + 0.01f) * w, (rect[3] + 0.01f) * h};
	for (int i = 0; i < 4; i++) // far off the buffer (or not a number): its edge, before the conversion to int
		p[i] = p[i] > -64.0f ? (p[i] < 16384.0f ? p[i] : 16384.0f) : -64.0f;
	struct qhr r = {((int)p[0] + 64) / 32 * 32 - 64, ((int)p[1] + 64) / 32 * 32 - 64, ((int)p[2] + 95) / 32 * 32 - 32,
	                ((int)p[3] + 95) / 32 * 32 - 32};
	return (struct qhr){qhr_clamp(r.x0, 0, w), qhr_clamp(r.y0, 0, h), qhr_clamp(r.x1, 0, w), qhr_clamp(r.y1, 0, h)};
}

//! A quad drawn into a buffer whose contents are in *dirty (`known`: it was cleared whole once): the pass's area, and
//! in *clear whether it is cleared first (the frame's first quad). Updates *dirty and *known.
static inline struct qhr qhr_pass(struct qhr *dirty, bool *known, struct qhr quad, bool first, int w, int h, bool *clear)
{
	*clear = first;
	struct qhr area = quad;
	if (first) {
		area = *known ? qhr_union(*dirty, quad) : (struct qhr){0, 0, w, h};
		*dirty = quad;
		*known = true;
	} else {
		*dirty = qhr_union(*dirty, quad);
	}
	return area;
}
