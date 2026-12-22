// Unit test of quest1_blackhold.h: the PC's short black pictures are left out; a game's lights that flash in a dark scene
// (Beat Saber, 2026-12-22) and its own cuts to black are not. Build: gcc -std=gnu11 -O2 test_blackhold.c -o test_blackhold
#include "quest1_blackhold.h"

#include <stdio.h>
#include <string.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

#define PERIOD 13923000ull
static uint64_t t = 1000000000ull;
static struct q1_blackhold b;

//! A picture whose first lit samples have light and the others are at the decoder's black
static bool pic(unsigned lit)
{
	uint8_t l[Q1_BLACK_N];
	for (unsigned i = 0; i < Q1_BLACK_N; i++)
		l[i] = i < lit ? (uint8_t)(60 + i % 100) : 16;
	return q1_blackhold(&b, l, t += PERIOD);
}

int main(void)
{
	// nothing before: a black picture is shown
	CHECK(!pic(0));
	// the PC's glitch: 1 to 4 black pictures between two of the game, with a controller's laser left on them or not
	for (unsigned n = 1; n <= 4; n++) {
		for (int i = 0; i < 20; i++)
			CHECK(!pic(400));
		for (unsigned i = 0; i < n; i++)
			CHECK(pic(i % 2 ? 0 : 8));
	}
	CHECK(!pic(400));
	CHECK(b.runs == 4 && b.held == 10 && b.went_on == 0);

	// a song: the lights flash 5 times a second over a dark scene with the notes and the sabers (10 to 36 % of it lit)
	for (int i = 0; i < 72 * 30; i++)
		CHECK(!pic(i % 14 < 4 ? 480 : 51 + i % 133));
	CHECK(b.held == 10);

	// the game's own cut to black: shown after 4 pictures, and for as long as it lasts
	CHECK(!pic(500));
	for (int i = 0; i < 300; i++)
		CHECK(pic(0) == (i < 4));
	CHECK(b.went_on == 1);
	// from a scene that was nearly black already: at once
	CHECK(!pic(60));
	CHECK(!pic(0));

	// a picture too old is not shown again
	CHECK(!pic(400));
	t += Q1_BLACK_AGE_NS;
	CHECK(!pic(0));

	// a dark scene with noise just over the decoder's black is a picture
	uint8_t l[Q1_BLACK_N];
	memset(l, 21, sizeof(l));
	CHECK(!pic(400));
	CHECK(!q1_blackhold(&b, l, t += PERIOD));
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
