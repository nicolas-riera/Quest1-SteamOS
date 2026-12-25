// Unit test of quest1_picture_size.h: a stream's start is composited by Monado before its picture's size is known, and a wrong guess goes at once.
// Build: gcc -std=gnu11 -O2 test_picture_size.c -o test_picture_size
#include <stdio.h>

#include "quest1_picture_size.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("%s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

//! quest1_compose.c's side of it: the buffers, asked for by each frame, and freed at the next one's end
struct buffers
{
	uint32_t w, h, n;
	bool blank;
	int made;
};

//! A frame of vrcompositor's while a stream runs, its last picture of last_w x last_h: composited by Monado?
static bool frame(struct buffers *b, uint32_t last_w, uint32_t last_h, bool picture)
{
	uint32_t w, h;
	q1_picture_size(last_w, last_h, &w, &h);
	const bool fits = !b->n || (b->w == w && b->h == h);
	if (fits && !b->n)
		*b = (struct buffers){w, h, 1, true, b->made + 1};
	if (fits && picture)
		b->blank = false;
	if (q1_picture_wrong(fits, b->blank))
		b->n = 0;
	return fits;
}

int main(void)
{
	uint32_t w, h;
	q1_picture_size(0, 0, &w, &h);
	CHECK(w == 1024 && h == 4096);
	q1_picture_size(1536, 6144, &w, &h);
	CHECK(w == 1536 && h == 6144);

	// the first stream of a SteamVR: every frame from vrlink's connection on, and the pictures when they come
	struct buffers b = {0};
	for (int i = 0; i < 500; i++)
		CHECK(frame(&b, 0, 0, false));
	for (int i = 0; i < 500; i++)
		CHECK(frame(&b, 1024, 4096, true));
	CHECK(b.made == 1);
	// a PC that sends another size: one frame the old way, no more
	b = (struct buffers){0};
	for (int i = 0; i < 100; i++)
		CHECK(frame(&b, 0, 0, false));
	CHECK(!frame(&b, 1536, 6144, true));
	for (int i = 0; i < 100; i++)
		CHECK(frame(&b, 1536, 6144, true));
	CHECK(b.made == 2 && b.w == 1536);
	// buffers that hold a picture stay when the size changes in a stream: Monado may be reading them (the 10 s without a frame)
	CHECK(!frame(&b, 1024, 4096, true));
	CHECK(b.n == 1 && b.w == 1536);
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
