// test_strips.c: a big draw in strips (quest1_strips.h): they cover it once, none is much larger than asked for, a small one stays whole.
// Exits non-zero on a failure.
#include "quest1_strips.h"

#include <stdio.h>

int main(void)
{
	int fails = 0;
#define CHECK(c) \
	do \
		if (!(c)) \
			fails++, printf("%s:%d: %s\n", __FILE__, __LINE__, #c); \
	while (0)
	CHECK(q1_strips(930, 1024) == 8); // SteamVR's settings, the first level: 2.6 to 4 ms in one
	CHECK(q1_strips(960, 540) >= 2);
	CHECK(q1_strips(465, 512) == 1); // the second: it is short, and a pass costs 0.05 ms
	CHECK(q1_strips(1, 1) == 1 && q1_strips(0, 0) == 1);
	CHECK(q1_strips(1u << 20, 2) == 2); // (never more than rows)
	for (uint32_t h = 1; h < 3000; h += 7)
		for (uint32_t w = 1; w < 4000; w += 131) {
			const uint32_t n = q1_strips(w, h);
			uint32_t to = 0;
			for (uint32_t k = 0; k < n; k++) {
				const uint32_t a = q1_strip_at(k, n, h), b = q1_strip_at(k + 1, n, h);
				CHECK(a == to && b > a);
				CHECK(n == 1 || n == h || (uint64_t)(b - a - 1) * w <= Q1_STRIP_PIXELS);
				to = b;
			}
			CHECK(to == h);
		}
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
