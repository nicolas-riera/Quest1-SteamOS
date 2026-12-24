// Unit test of quest1_pose_mems.h: an app's two memories in turn are each mapped once.
// Build: gcc -std=gnu11 -O2 test_pose_mems.c -o test_pose_mems
#include "quest1_pose_mems.h"

#include <stdio.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c)) \
			fails++, fprintf(stderr, "%d: %s\n", __LINE__, #c); \
	} while (0)

int main(void)
{
	static struct q1_pose_mems s;
	static const uint8_t bytes[5];
	int mapped = 0;
	bool fresh;
	for (int frame = 0; frame < 100; frame++) {
		const uint64_t mem = 0x100 + (uint64_t)(frame & 1);
		const int k = q1_pose_mem(&s, mem, &fresh);
		CHECK(k >= 0);
		if (fresh)
			s.m[k].map = &bytes[frame & 1], mapped++;
		CHECK(q1_pose_mem_map(&s, 0x100) == &bytes[0] && (frame == 0 || q1_pose_mem_map(&s, 0x101) == &bytes[1]));
	}
	CHECK(mapped == 2);
	CHECK(!q1_pose_mem_map(&s, 0x102) && !q1_pose_mem_map(&s, 0));
	q1_pose_mem_forget(&s, 0x100); // freed: its handle may come again for another
	CHECK(!q1_pose_mem_map(&s, 0x100) && q1_pose_mem_map(&s, 0x101));
	for (uint64_t m = 0x200; m < 0x203; m++)
		CHECK(q1_pose_mem(&s, m, &fresh) >= 0 && fresh);
	CHECK(q1_pose_mem(&s, 0x300, &fresh) == -1 && !fresh); // full: left as it is
	CHECK(q1_pose_mem_map(&s, 0x101) == &bytes[1]);
	// an app that starts has nothing to show; one that drew shows it, also while it stops on the ring's first place for seconds; one that
	// went has to draw again
	struct q1_pose_app a = {0};
	uint64_t t = 5000000000ull;
	const uint64_t frame = 13900000ull;
	for (int i = 0; i < 100; i++, t += frame)
		CHECK(!q1_pose_app_shows(&a, 0, t));
	CHECK(!q1_pose_app_shows(&a, 0x3f800000, t += frame));
	for (uint32_t i = 1; i < 30; i++)
		CHECK(q1_pose_app_shows(&a, i % 3, t += frame));
	for (int i = 0; i < 300; i++)
		CHECK(q1_pose_app_shows(&a, 0, t += frame));
	CHECK(!q1_pose_app_shows(&a, 0, t += 600000000ull));
	CHECK(q1_pose_app_shows(&a, 2, t += frame));
	if (!fails)
		puts("ok");
	return fails != 0;
}
