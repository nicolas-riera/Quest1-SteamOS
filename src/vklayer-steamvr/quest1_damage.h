// quest1_damage.h: the part of a frame the X11 WSI copies to the window (issue #36).
//
// 2026-12-18: the WSI copied every frame in full: an invalidation of the readback buffer's cache, a memcpy of the whole
// image into X's shared memory and an XShmPutImage of all of it, also when Chromium had changed a few pixels (a caret,
// a spinner, a hover). Android's loader under the blob offers VK_KHR_incremental_present, so ANGLE already gives the
// changed rectangles at each present (VkPresentRegionsKHR); the WSI now copies only their bounding box. The window
// keeps the rest from the frames before, so a frame that did not reach the window (a direct frame to q1apps, a window
// of another size) makes the next one whole.
//
// No Vulkan in here (tests/test_native.py builds test_damage.c on the PC).
#ifndef QUEST1_DAMAGE_H
#define QUEST1_DAMAGE_H

#include <stdint.h>

struct q1_rect {
	uint32_t x, y, w, h;
};

struct q1_rect_in {
	int32_t x, y;
	uint32_t w, h;
};

/// The bounding box of n rectangles, clipped to a w x h image. The whole image when n is 0 or rects is NULL (no damage
/// given: everything may have changed). An empty box (w = 0) when every rectangle lies outside the image or is empty.
static inline struct q1_rect q1_damage_box(const struct q1_rect_in *rects, uint32_t n, uint32_t w, uint32_t h)
{
	struct q1_rect all = {0, 0, w, h};
	if (!rects || n == 0)
		return all;
	int64_t x0 = INT64_MAX, y0 = INT64_MAX, x1 = INT64_MIN, y1 = INT64_MIN;
	for (uint32_t i = 0; i < n; i++) {
		int64_t a = rects[i].x, b = rects[i].y, c = a + rects[i].w, d = b + rects[i].h;
		if (a < 0)
			a = 0;
		if (b < 0)
			b = 0;
		if (c > (int64_t)w)
			c = w;
		if (d > (int64_t)h)
			d = h;
		if (c <= a || d <= b)
			continue;
		if (a < x0)
			x0 = a;
		if (b < y0)
			y0 = b;
		if (c > x1)
			x1 = c;
		if (d > y1)
			y1 = d;
	}
	struct q1_rect r = {0, 0, 0, 0};
	if (x1 > x0 && y1 > y0) {
		r.x = (uint32_t)x0;
		r.y = (uint32_t)y0;
		r.w = (uint32_t)(x1 - x0);
		r.h = (uint32_t)(y1 - y0);
	}
	return r;
}

#endif
