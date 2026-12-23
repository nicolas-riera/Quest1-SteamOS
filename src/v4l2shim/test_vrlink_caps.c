// Unit test of quest1_vrlink_caps.h: with the lists the PC's SteamVR logged on 2026-12-23, the headset's own gets 36, and
// both sides then have it; the other lists, an unknown one and a SteamVR that has 36 already are left alone.
// Build: gcc -std=gnu11 -O2 test_vrlink_caps.c
#include "quest1_vrlink_caps.h"

#include <stdio.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

static uint64_t list(const int *n, int count)
{
	uint64_t m = 0;
	for (int i = 0; i < count; i++)
		m |= Q1_CAP(n[i]);
	return m;
}
#define LIST(...) list((const int[]){__VA_ARGS__}, sizeof((const int[]){__VA_ARGS__}) / sizeof(int))

int main(void)
{
	const uint64_t pc = LIST(1, 2, 3, 5, 6, 8, 9, 10, 11, 14, 15, 16, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28, 29, 30, 31,
	                         32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 43, 45, 47, 50);
	const uint64_t headset = LIST(1, 2, 3, 5, 6, 8, 9, 10, 11, 14, 15, 16, 18, 19, 20, 21, 23, 24, 25, 26, 27, 28, 29, 30,
	                              31, 32, 33, 34, 35, 37, 38, 39, 40, 41, 43, 45, 47);

	CHECK(!(pc & headset & Q1_CAP_OVERLAY_FOCUS)); // the bug
	CHECK(pc & q1_caps_told(0, headset) & Q1_CAP_OVERLAY_FOCUS);
	CHECK((q1_caps_told(0, headset) ^ headset) == Q1_CAP(36)); // and nothing else changes
	CHECK(q1_caps_told(0, pc) == pc);                          // a SteamVR that has it: as it is
	for (int l = 1; l < 4; l++)
		CHECK(q1_caps_told(l, headset) == headset); // Steam's list, and the PC's two
	CHECK(q1_caps_told(0, 0) == 0);                 // no list yet
	CHECK(q1_caps_told(0, 0x7f00123456780000ull) == 0x7f00123456780000ull); // something else answered: a pointer
	if (!fails)
		puts("ok");
	return fails != 0;
}
