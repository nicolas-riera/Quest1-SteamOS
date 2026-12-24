// quest1_eyerect.h: the parts of an eye a frame clears. A buffer's colour and depth are kept beside it, cell by cell: whatever is drawn, what
// is shown is what the whole eye cleared each time would show, and every draw finds its depth cleared, and nobody's cleared after it.
#include "quest1_eyerect.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c) do { if (!(c)) { if (fails++ < 10) printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define W 47 // cells
#define H 52
static const int w = 1500, h = 1664; // (1500 is no multiple of 32)

//! The cells c as rectangles, into b: none twice, none beyond the eye, few of them
static unsigned paint(struct qer_cells c, unsigned char b[H][W], int v)
{
	static unsigned char n[H][W];
	memset(n, 0, sizeof(n));
	const unsigned cells = qer_count(&c);
	struct qhr r[5];
	unsigned total = 0, seen = 0;
	for (unsigned k; (k = qer_take(&c, w, h, r, 5)) > 0; total += k) {
		for (unsigned i = 0; i < k; i++) {
			CHECK(!qhr_none(r[i]) && r[i].x0 % 32 == 0 && r[i].y0 % 32 == 0 && r[i].x1 <= w && r[i].y1 <= h);
			CHECK((r[i].x1 % 32 == 0 || r[i].x1 == w) && (r[i].y1 % 32 == 0 || r[i].y1 == h));
			for (int y = r[i].y0 / 32; y < (r[i].y1 + 31) / 32; y++)
				for (int x = r[i].x0 / 32; x < (r[i].x1 + 31) / 32; x++) {
					CHECK(n[y][x]++ == 0);
					b[y][x] = (unsigned char)v;
					seen++;
				}
		}
	}
	CHECK(seen == cells && qer_count(&c) == 0);
	return total;
}

int main(void)
{
	static unsigned char color[4][H][W], meant[H][W], depth[H][W], all[H][W];
	struct qer_buf b[4];
	memset(b, 0, sizeof(b));
	// all of an eye is one rectangle; one with a hole is what lies around the hole's whole cells
	struct qer_cells c = qer_none();
	qer_add(&c, (struct qhr){-50, -50, 5000, 5000}, w, h);
	CHECK(qer_count(&c) == W * H && paint(c, all, 1) == 1);
	c = qer_none();
	qer_add_around(&c, (struct qhr){320, 320, 640, 640}, (struct qhr){330, 330, 630, 630}, w, h);
	CHECK(qer_count(&c) == 100 - 64 && paint(c, all, 1) == 4);
	c = qer_none();
	qer_add_around(&c, (struct qhr){320, 320, 640, 640}, (struct qhr){400, 400, 410, 410}, w, h);
	CHECK(qer_count(&c) == 100);
	qer_add(&c, (struct qhr){10, 10, 10, 700}, w, h); // nothing
	CHECK(qer_count(&c) == 100);
	// panels that move, come and go, some with a hole that nothing is drawn into, now and then one of an unknown place, over four buffers
	// taken in turn
	srand(7);
	double colors = 0, depths = 0;
	unsigned rects = 0, frames = 40000;
	int cx = 700, cy = 800, vx = 0, vy = 0;
	memset(color, 99, sizeof(color));
	for (unsigned i = 0; i < frames; i++) {
		const int k = rand() % 50 ? (int)(i % 4) : rand() % 4;
		vx = qhr_clamp(vx + rand() % 9 - 4, -40, 40), vy = qhr_clamp(vy + rand() % 9 - 4, -40, 40);
		cx += vx, cy += vy;
		if (cx < -100 || cx > w + 100 || cy < -100 || cy > h + 100) // (it comes back)
			cx = rand() % w, cy = rand() % h, vx = vy = 0;
		memset(meant, 0, sizeof(meant));
		memset(depth, 99, sizeof(depth)); // an older frame's
		if (b[k].known) {
			colors += qer_count(&b[k].held);
			rects += paint(b[k].held, color[k], 0);
			b[k].depth = qer_none();
		} else {
			memset(color[k], 0, sizeof(color[k]));
			memset(depth, 0, sizeof(depth));
			b[k].known = true;
			b[k].depth = qer_none();
			qer_add(&b[k].depth, (struct qhr){0, 0, w, h}, w, h);
		}
		b[k].held = qer_none();
		for (int d = rand() % 5; d > 0; d--) {
			const int s = 60 + 100 * d, x = cx + rand() % 400 - 200, y = cy + rand() % 400 - 200;
			const struct qhr r = {x - s, y - s, x + s, y + s}, hole = {x - s + 40, y - s + 50, x + s - 45, y + s - 60};
			const bool unknown = rand() % 200 == 0, holed = rand() % 3 == 0;
			c = qer_none();
			if (unknown)
				qer_add(&c, (struct qhr){0, 0, w, h}, w, h);
			else if (holed)
				qer_add_around(&c, r, hole, w, h);
			else
				qer_add(&c, r, w, h);
			struct qer_cells need = c;
			qer_or(&b[k].held, &c);
			if (qer_sub(&need, &b[k].depth)) {
				qer_or(&b[k].depth, &need);
				depths += qer_count(&need);
				struct qer_cells t = need;
				for (int gy = 0; gy < H; gy++)
					for (int gx = 0; gx < W; gx++)
						CHECK(!((t.row[gy] >> gx) & 1) || depth[gy][gx] == 99); // nobody drew there before
				rects += paint(need, depth, 0);
			}
			for (int py = 5; py < h; py += 16)
				for (int px = 5; px < w; px += 16) {
					const bool in = unknown || (px >= r.x0 && px < r.x1 && py >= r.y0 && py < r.y1);
					const bool out = !unknown && holed && px >= hole.x0 && px < hole.x1 && py >= hole.y0 && py < hole.y1;
					if (!in || out)
						continue;
					CHECK(depth[py / 32][px / 32] != 99);
					depth[py / 32][px / 32] = color[k][py / 32][px / 32] = meant[py / 32][px / 32] = (unsigned char)d;
				}
		}
		if (memcmp(color[k], meant, sizeof(meant))) {
			CHECK(!"the picture is the one that was meant");
			break;
		}
		if (rand() % 500 == 0)
			b[k].known = false, memset(color[k], 77, sizeof(color[k])); // something else drew into it
	}
	CHECK(rects < frames * 24);
	if (!fails)
		printf("ok: %.0f %% of the colour cleared, %.0f %% of the depth, %.1f rectangles a frame\n", 100 * colors / frames / (W * H),
		       100 * depths / frames / (W * H), (double)rects / frames);
	return fails != 0;
}
