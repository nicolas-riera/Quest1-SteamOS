// test_damage.c: quest1_damage.h, the part of a frame the X11 WSI copies to the window (issue #36). Exits 0 when every
// check passes. Built and run by tests/test_native.py.
#include <stdio.h>

#include "quest1_damage.h"

static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL line %d: %s\n", __LINE__, #c); \
			failed = 1; \
		} \
	} while (0)

static int is(struct q1_rect r, uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
	return r.x == x && r.y == y && r.w == w && r.h == h;
}

int main(void)
{
	// no damage given: the whole image
	CHECK(is(q1_damage_box(NULL, 0, 1280, 800), 0, 0, 1280, 800));
	struct q1_rect_in one = {10, 20, 30, 40};
	CHECK(is(q1_damage_box(&one, 0, 1280, 800), 0, 0, 1280, 800));

	// one rectangle inside: itself
	CHECK(is(q1_damage_box(&one, 1, 1280, 800), 10, 20, 30, 40));

	// two apart: their bounding box
	struct q1_rect_in two[2] = {{10, 20, 30, 40}, {100, 5, 10, 10}};
	CHECK(is(q1_damage_box(two, 2, 1280, 800), 10, 5, 100, 55));

	// clipped to the image, on every side
	struct q1_rect_in out[2] = {{-5, -7, 20, 20}, {1270, 790, 50, 50}};
	CHECK(is(q1_damage_box(out, 1, 1280, 800), 0, 0, 15, 13));
	CHECK(is(q1_damage_box(out + 1, 1, 1280, 800), 1270, 790, 10, 10));
	CHECK(is(q1_damage_box(out, 2, 1280, 800), 0, 0, 1280, 800));

	// empty or wholly outside: nothing to copy
	struct q1_rect_in none[3] = {{5, 5, 0, 10}, {2000, 10, 10, 10}, {10, -50, 10, 20}};
	CHECK(q1_damage_box(none, 3, 1280, 800).w == 0);
	// an empty one next to a real one: the real one only
	struct q1_rect_in mix[2] = {{5, 5, 0, 10}, {50, 60, 7, 8}};
	CHECK(is(q1_damage_box(mix, 2, 1280, 800), 50, 60, 7, 8));

	// huge values do not overflow
	struct q1_rect_in big = {2147483000, 2147483000, 4000000000u, 4000000000u};
	CHECK(q1_damage_box(&big, 1, 1280, 800).w == 0);
	struct q1_rect_in wide = {-2147483647, 0, 4000000000u, 1};
	CHECK(is(q1_damage_box(&wide, 1, 1280, 800), 0, 0, 1280, 1));

	if (!failed)
		printf("damage: all checks passed\n");
	return failed;
}
