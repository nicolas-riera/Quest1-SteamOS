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

static void add_around(struct qer_cells *c, struct qhr r, struct qhr hole, int ew, int eh)
{
	struct qer_cells a = qer_none();
	qer_add(&a, r, ew, eh);
	qer_out_of(&a, hole, ew, eh);
	qer_or(c, &a);
}

static float rnd(float a, float b) { return a + (b - a) * (float)rand() / (float)RAND_MAX; }

//! Every point of a triangle, of a line, near the eye or off it, lies in the outline's cells; a thin one is far less than its box
static void outlines(void)
{
	double thin = 0, box = 0;
	for (int t = 0; t < 4000; t++) {
		float p[4][2], s[6][4];
		const int n = t % 2 ? 4 : 2;
		p[0][0] = rnd(-400, 1900), p[0][1] = rnd(-400, 2000);
		for (int k = 1; k < 4; k++)
			p[k][0] = rnd(-400, 1900), p[k][1] = t % 7 ? rnd(-400, 2000) : p[0][1];
		unsigned ns = 0;
		for (int a = 0; a < n; a++) // (all the pairs: the outline's sides are among them)
			for (int b = a + 1; b < n; b++, ns++)
				memcpy(s[ns], p[a], sizeof(p[a])), memcpy(s[ns] + 2, p[b], sizeof(p[b]));
		struct qer_cells c = qer_none(), r = qer_none();
		qer_add_outline(&c, (const float(*)[4])s, ns, 4, w, h);
		float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
		for (int k = 0; k < n; k++)
			for (int i = 0; i < 2; i++)
				lo[i] = fminf(lo[i], p[k][i]), hi[i] = fmaxf(hi[i], p[k][i]);
		for (int k = 0; k < 40; k++) {
			float a[4], sum = 0, x = rnd(-3, 3), y = rnd(-3, 3);
			for (int i = 0; i < n; i++)
				sum += a[i] = k % 3 ? rnd(0, 1) : (float)(rand() % 2) + 1e-3f;
			for (int i = 0; i < n; i++)
				x += a[i] / sum * p[i][0], y += a[i] / sum * p[i][1];
			if (x >= 0 && x < w && y >= 0 && y < h)
				CHECK((c.row[(int)y / 32] >> ((int)x / 32)) & 1);
		}
		qer_add(&r, (struct qhr){(int)floorf(lo[0]) - 5, (int)floorf(lo[1]) - 5, (int)hi[0] + 6, (int)hi[1] + 6}, w, h);
		struct qer_cells more = c;
		CHECK(!qer_sub(&more, &r)); // (never beyond the box)
		if (n == 2)
			thin += qer_count(&c), box += qer_count(&r);
	}
	CHECK(thin < 0.25 * box);
	struct qer_cells c = qer_none();
	const float bad[2][4] = {{0.0f / 0.0f, 0, 100, 100}, {-1e30f, -1e30f, 1e30f, 1e30f}};
	qer_add_outline(&c, bad, 2, 4, w, h); // (no crash; quest1_backdrop.h gives none)
}

//! A few rectangles over any cells: all of them, inside the eye, and not much more than them
static void few(void)
{
	double held = 0, cleared = 0;
	for (int t = 0; t < 3000; t++) {
		struct qer_cells c = qer_none();
		for (int k = rand() % 5; k > 0; k--) {
			const int x = rand() % w, y = rand() % h, s = 20 + rand() % 300;
			if (k % 2) {
				const float l[1][4] = {{(float)x, (float)y, rnd(0, 1500), rnd(0, 1664)}};
				qer_add_outline(&c, l, 1, 4, w, h);
			} else {
				add_around(&c, (struct qhr){x - s, y - s, x + s, y + s}, (struct qhr){x - s + 70, y - s + 70, x + s - 70, y + s - 70}, w, h);
			}
		}
		struct qhr r[QER_FEW];
		struct qer_cells got = qer_none(), left = c;
		const unsigned n = qer_few(c, w, h, r);
		CHECK(n <= QER_FEW && (n == 0) == (qer_count(&c) == 0));
		for (unsigned i = 0; i < n; i++) {
			CHECK(!qhr_none(r[i]) && r[i].x0 >= 0 && r[i].y0 >= 0 && r[i].x1 <= w && r[i].y1 <= h);
			qer_add(&got, r[i], w, h);
		}
		CHECK(!qer_sub(&left, &got));
		held += qer_count(&c), cleared += qer_count(&got);
		const struct qer_cells g = qer_grown(&c, w, h);
		left = c;
		CHECK(!qer_sub(&left, &g));
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				int near = 0;
				for (int j = -1; j <= 1; j++)
					for (int i = -1; i <= 1; i++)
						near |= y + j >= 0 && y + j < H && x + i >= 0 && x + i < W && (c.row[y + j] >> (x + i)) & 1;
				CHECK(((g.row[y] >> x) & 1) == (unsigned)near);
			}
		CHECK((g.row[0] >> W) == 0 && g.row[H] == 0);
	}
	CHECK(cleared < 2.2 * held);
}

int main(void)
{
	outlines();
	few();
	static unsigned char color[4][H][W], meant[H][W], depth[H][W], all[H][W];
	struct qer_buf b[4];
	memset(b, 0, sizeof(b));
	// all of an eye is one rectangle; one with a hole is what lies around the hole's whole cells
	struct qer_cells c = qer_none();
	qer_add(&c, (struct qhr){-50, -50, 5000, 5000}, w, h);
	CHECK(qer_count(&c) == W * H && paint(c, all, 1) == 1);
	c = qer_none();
	add_around(&c, (struct qhr){320, 320, 640, 640}, (struct qhr){330, 330, 630, 630}, w, h);
	CHECK(qer_count(&c) == 100 - 64 && paint(c, all, 1) == 4);
	c = qer_none();
	add_around(&c, (struct qhr){320, 320, 640, 640}, (struct qhr){400, 400, 410, 410}, w, h);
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
				add_around(&c, r, hole, w, h);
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
	{ // the menu's veil: a buffer cleared whole and one cleared in parts hold the same
		float veil[4] = {0, 0, 0, 0.47f};
		CHECK(qer_clear_to_nothing(veil) == 0.47f && veil[0] == 0 && veil[1] == 0 && veil[2] == 0 && veil[3] == 0);
	}
	if (!fails)
		printf("ok: %.0f %% of the colour cleared, %.0f %% of the depth, %.1f rectangles a frame\n", 100 * colors / frames / (W * H),
		       100 * depths / frames / (W * H), (double)rects / frames);
	return fails != 0;
}
