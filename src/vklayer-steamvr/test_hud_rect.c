// test_hud_rect.c: quest1_hud_rect.h against a buffer of pixels: whatever quads come, frame after frame, the buffer
// holds this frame's quads and nothing else. Exits 0 when every check passes. Built and run by tests/test_native.py.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quest1_hud_rect.h"

#define W 1500
#define H 1664
static unsigned char buf[H][W], want[H][W];
static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL line %d: %s\n", __LINE__, #c); \
			failed = 1; \
		} \
	} while (0)

static void fill(unsigned char b[H][W], struct qhr r, int v)
{
	for (int y = r.y0; y < r.y1; y++)
		memset(&b[y][r.x0], v, (size_t)(r.x1 - r.x0));
}

int main(void)
{
	memset(buf, 99, sizeof(buf)); // a new buffer holds anything
	struct qhr dirty = {0, 0, 0, 0};
	bool known = false;
	srand(3);
	long cleared = 0;
	for (int frame = 0; frame < 60; frame++) {
		memset(want, 0, sizeof(want));
		const int n = 1 + rand() % 3;
		for (int i = 0; i < n; i++) {
			float u = (float)rand() / RAND_MAX * 1.2f - 0.1f, v = (float)rand() / RAND_MAX * 1.2f - 0.1f;
			float rect[4] = {u, v, u + 0.04f + 0.2f * (float)rand() / RAND_MAX, v + 0.04f};
			struct qhr q = qhr_quad(rect, W, H);
			CHECK(q.x0 >= 0 && q.y0 >= 0 && q.x1 <= W && q.y1 <= H);
			bool clear;
			struct qhr a = qhr_pass(&dirty, &known, q, i == 0, W, H, &clear);
			CHECK(qhr_none(q) || (a.x0 <= q.x0 && a.y0 <= q.y0 && a.x1 >= q.x1 && a.y1 >= q.y1)); // drawn inside
			if (clear) {
				fill(buf, a, 0);
				if (frame)
					cleared += (long)(a.x1 - a.x0) * (a.y1 - a.y0);
			}
			if (qhr_none(q))
				continue;
			// the quad itself, without its margin
			struct qhr in = {qhr_clamp((int)(rect[0] * W), 0, W), qhr_clamp((int)(rect[1] * H), 0, H),
			                 qhr_clamp((int)(rect[2] * W), 0, W), qhr_clamp((int)(rect[3] * H), 0, H)};
			CHECK(qhr_none(in) || (in.x0 >= q.x0 && in.y0 >= q.y0 && in.x1 <= q.x1 && in.y1 <= q.y1));
			fill(buf, in, i + 1);
			fill(want, in, i + 1);
		}
		CHECK(memcmp(buf, want, sizeof(buf)) == 0);
	}
	// the watching icon, at the same place frame after frame: a pass of its own size
	float icon[4] = {0.40f, 0.05f, 0.44f, 0.09f};
	bool clear;
	qhr_pass(&dirty, &known, qhr_quad(icon, W, H), true, W, H, &clear);
	struct qhr a = qhr_pass(&dirty, &known, qhr_quad(icon, W, H), true, W, H, &clear);
	CHECK(clear && (a.x1 - a.x0) * (a.y1 - a.y0) < W * H / 50);
	// behind the eye (the whole buffer), or not a number
	float all[4] = {0, 0, 1, 1}, nan4[4] = {0.0f / 0.0f, 1e30f, -1e30f, 1e30f};
	a = qhr_quad(all, W, H);
	CHECK(a.x0 == 0 && a.y0 == 0 && a.x1 == W && a.y1 == H);
	a = qhr_quad(nan4, W, H);
	CHECK(a.x0 >= 0 && a.x1 <= W && a.y0 >= 0 && a.y1 <= H);
	if (!failed)
		printf("test_hud_rect: all checks passed\n");
	return failed;
}
