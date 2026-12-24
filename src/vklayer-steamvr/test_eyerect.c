// quest1_eyerect.h: the part of an eye a frame clears and stores. A buffer of pixels is kept beside it: whatever is drawn, what is shown is
// what the whole eye cleared each time would show.
#include "quest1_eyerect.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
#define W 47 // in 32s, as the areas are
#define H 52

static unsigned char px[4][H][W], meant[H][W];

static void fill(unsigned char b[H][W], struct qhr r, int v)
{
	for (int y = r.y0 / 32; y < (r.y1 + 31) / 32; y++)
		for (int x = r.x0 / 32; x < (r.x1 + 31) / 32; x++)
			b[y][x] = (unsigned char)v;
}

int main(void)
{
	const int w = 1500, h = 1664; // (1500 is no multiple of 32)
	struct qer_eye f;
	struct qer_buf b[4];
	memset(&f, 0, sizeof(f));
	memset(b, 0, sizeof(b));
	// nothing is known: whole, until each buffer was drawn into once
	struct qhr a = qer_start(&f, &b[0], w, h);
	CHECK(a.x0 == 0 && a.y0 == 0 && a.x1 == w && a.y1 == h);
	struct qhr panel = {512, 640, 1024, 1056};
	CHECK(qer_draw(&f, &b[0], &panel, a, w, h));
	a = qer_start(&f, &b[1], w, h);
	CHECK(a.x1 - a.x0 == w && a.y1 - a.y0 == h);
	CHECK(qer_draw(&f, &b[1], &panel, a, w, h));
	a = qer_start(&f, &b[0], w, h);
	CHECK(a.x0 == 480 && a.y0 == 608 && a.x1 == 1056 && a.y1 == 1088);
	CHECK(qer_draw(&f, &b[0], &panel, a, w, h));
	// a draw beside it does not fit; one of an unknown place never does, and the next frames are whole until it is gone
	struct qhr far = {0, 0, 64, 64};
	CHECK(!qer_draw(&f, &b[0], &far, a, w, h));
	CHECK(!qer_draw(&f, &b[0], NULL, a, w, h) && qer_draw(&f, &b[0], NULL, (struct qhr){0, 0, w, h}, w, h));
	a = qer_start(&f, &b[1], w, h);
	CHECK(a.x1 - a.x0 == w);
	a = qer_start(&f, &b[2], w, h); // (this buffer was never drawn into)
	CHECK(a.x1 - a.x0 == w);
	a = qer_start(&f, &b[1], w, h); // nothing drawn any more, nothing left in it: the least there is
	CHECK(a.x0 == 0 && a.y0 == 0 && a.x1 == 32 && a.y1 == 32);
	// what is around an area, and the area, are the eye, once each
	struct qhr r[4];
	unsigned char n[H][W];
	const struct qhr in = {480, 608, 1056, 1088};
	memset(n, 0, sizeof(n));
	fill(n, in, 1);
	int px_n = (in.x1 - in.x0) * (in.y1 - in.y0);
	for (unsigned i = 0, k = qer_around(in, w, h, r); i < k; i++)
		px_n += (r[i].x1 - r[i].x0) * (r[i].y1 - r[i].y0);
	CHECK(px_n == w * h);
	CHECK(qer_around((struct qhr){0, 0, w, h}, w, h, r) == 0);
	// panels that move, come and go, now and then one of an unknown place, over four buffers taken in turn, a frame lost sometimes:
	// always the picture that was meant
	memset(&f, 0, sizeof(f));
	memset(b, 0, sizeof(b));
	memset(px, 99, sizeof(px));
	srand(7);
	double sum = 0;
	int cx = 700, cy = 800, vx = 0, vy = 0, frames = 40000, grown = 0;
	for (int i = 0; i < frames; i++) {
		const int k = rand() % 50 ? i % 4 : rand() % 4;
		vx += rand() % 9 - 4, vy += rand() % 9 - 4;
		vx = qhr_clamp(vx, -40, 40), vy = qhr_clamp(vy, -40, 40);
		cx = qhr_clamp(cx + vx, -100, w + 100), cy = qhr_clamp(cy + vy, -100, h + 100);
		struct qhr area = qer_start(&f, &b[k], w, h);
		CHECK(area.x0 % 32 == 0 && area.y0 % 32 == 0 && (area.x1 % 32 == 0 || area.x1 == w) && (area.y1 % 32 == 0 || area.y1 == h));
		sum += (double)(area.x1 - area.x0) * (area.y1 - area.y0) / ((double)w * h);
		memset(meant, 0, sizeof(meant));
		fill(px[k], area, 0);
		for (int d = rand() % 4; d > 0; d--) {
			const int s = 60 + 100 * d;
			const float rect[4] = {(float)(cx - s) / w, (float)(cy - s) / h, (float)(cx + s) / w, (float)(cy + s) / h};
			struct qhr q = qhr_quad(rect, w, h);
			const bool unknown = rand() % 200 == 0;
			if (qhr_none(q) && !unknown)
				continue;
			if (!qer_draw(&f, &b[k], unknown ? NULL : &q, area, w, h)) {
				area = (struct qhr){0, 0, w, h}; // (what is around it was transparent already)
				grown++;
			}
			CHECK(unknown || (q.x0 >= area.x0 && q.x1 <= area.x1 && q.y0 >= area.y0 && q.y1 <= area.y1));
			fill(px[k], unknown ? (struct qhr){96, 96, w, 640} : q, d);
			fill(meant, unknown ? (struct qhr){96, 96, w, 640} : q, d);
		}
		if (memcmp(px[k], meant, sizeof(meant))) {
			CHECK(!"the picture is the one that was meant");
			break;
		}
		if (rand() % 500 == 0)
			b[k].known = false, memset(px[k], 77, sizeof(px[k])); // something else drew into it
	}
	CHECK(sum / frames < 0.6 && grown < frames / 4);
	if (!fails)
		printf("ok: %.0f %% of the eye, made whole in %.1f %% of the frames\n", 100 * sum / frames, 100.0 * grown / frames);
	return fails != 0;
}
