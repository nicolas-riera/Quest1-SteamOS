// What of a page is copied, and in which pieces (quest1_webcopy.h).
#include "quest1_webcopy.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#define W 1860
#define H 2048
#define MOST 32

static unsigned char want[H][W], got[H][W];

//! Every changed pixel is in a piece, none is in two, and a piece is made of whole blocks and small enough. The pixels copied.
static long covered(const struct q1_web_damage *d)
{
	struct q1_web_rect p[MOST];
	const uint32_t n = q1_web_pieces(d, W, H, p, MOST);
	CHECK(n || !d->n);
	memset(got, 0, sizeof(got));
	long px = 0;
	for (uint32_t i = 0; i < n; i++) {
		CHECK(p[i].x0 >= 0 && p[i].y0 >= 0 && p[i].x1 <= W && p[i].y1 <= H && p[i].x0 < p[i].x1 && p[i].y0 < p[i].y1);
		CHECK(p[i].x0 % 16 == 0 && p[i].y0 % 16 == 0 && (p[i].x1 % 16 == 0 || p[i].x1 == W) && (p[i].y1 % 16 == 0 || p[i].y1 == H));
		CHECK(q1_web_area(p[i]) <= Q1_WEB_PIECE);
		px += (long)q1_web_area(p[i]);
		for (int y = p[i].y0; y < p[i].y1; y++)
			for (int x = p[i].x0; x < p[i].x1; x++)
				got[y][x]++;
	}
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			CHECK(got[y][x] <= 1 && got[y][x] >= want[y][x]);
	return px;
}

static void change(struct q1_web_damage *d, int x0, int y0, int x1, int y1)
{
	q1_web_add(d, (struct q1_web_rect){x0, y0, x1, y1});
	for (int y = y0; y < y1; y++)
		for (int x = x0; x < x1; x++)
			want[y][x] = 1;
}

int main(void)
{
	struct q1_web_damage d = {0};
	CHECK(covered(&d) == 0); // nothing changed: nothing copied

	change(&d, 0, 0, W, H); // a whole page: six pieces, as Steam's page has
	struct q1_web_rect p[MOST];
	CHECK(q1_web_pieces(&d, W, H, p, MOST) == 6 && covered(&d) == (long)W * H);
	CHECK(q1_web_pieces(&d, W, H, p, 5) == 0); // no room: said, not cut short

	memset(want, 0, sizeof(want));
	d.n = 0;
	for (int y = 700; y < 1084; y++) // as vrwebhelper writes a rectangle: row by row
		change(&d, 612, y, 1124, y + 1);
	CHECK(d.n == 1 && d.r[0].y0 == 700 && d.r[0].y1 == 1084 && covered(&d) < 1.2 * 512 * 384);

	change(&d, 40, 40, 60, 60); // far from it: apart
	CHECK(d.n == 2 && covered(&d) < 1.2 * 512 * 384 + 48 * 48);
	change(&d, 30, 30, 1800, 1200); // over both: one again
	CHECK(d.n == 1);
	covered(&d);

	srand(1);
	for (int k = 0; k < 60; k++) { // anything
		memset(want, 0, sizeof(want));
		struct q1_web_damage a = {0}, b = {0};
		for (int i = rand() % 12; i >= 0; i--) {
			const int x = rand() % W, y = rand() % H;
			change(i & 1 ? &a : &b, x, y, x + 1 + rand() % (W - x), y + 1 + rand() % (rand() % 3 ? (H - y + 9) / 10 : H - y));
		}
		q1_web_add_all(&a, &b);
		CHECK(a.n <= Q1_WEB_RECTS);
		covered(&a);
	}
	puts("ok");
	return 0;
}
