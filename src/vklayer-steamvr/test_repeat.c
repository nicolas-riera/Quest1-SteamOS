// Unit test of quest1_repeat.h: an older picture shown again is told, with how far back; new pictures, a picture
// repeated as it stays, and flat pictures are not. Build: gcc -std=gnu11 -O2 test_repeat.c -o test_repeat
#include "quest1_repeat.h"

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

//! picture number k's samples: each a different picture
static uint64_t pic(unsigned k)
{
	uint8_t l[512];
	for (unsigned i = 0; i < 512; i++)
		l[i] = (uint8_t)(16 + (i * 7 + k * 13) % 200);
	return q1_repeat_sig(l, 512);
}

int main(void)
{
	struct q1_repeat r;
	memset(&r, 0, sizeof(r));

	// new pictures, and one picture shown for several frames: nothing
	for (unsigned k = 0; k < 20; k++) {
		CHECK(q1_repeat_push(&r, pic(k)) == 0);
		CHECK(q1_repeat_push(&r, pic(k)) == 0);
	}
	// ... 17 18 19, then 18 again: one picture back is the last but one -> 2 back
	CHECK(q1_repeat_push(&r, pic(18)) == 2);
	CHECK(q1_repeat_push(&r, pic(20)) == 0);
	// 19 again: pushed so far 17 18 19 18 20 -> 19 is 3 back
	CHECK(q1_repeat_push(&r, pic(19)) == 3);
	// too far back (more than 8 pictures): not told
	CHECK(q1_repeat_push(&r, pic(5)) == 0);

	// flat pictures
	uint8_t flat[512], dark[512];
	memset(flat, 16, sizeof(flat));
	for (unsigned i = 0; i < 512; i++)
		dark[i] = (uint8_t)(16 + i % 6);
	CHECK(q1_repeat_flat(flat, 512));
	CHECK(q1_repeat_flat(dark, 512));
	uint8_t l[512];
	for (unsigned i = 0; i < 512; i++)
		l[i] = (uint8_t)(16 + (i * 7) % 200);
	CHECK(!q1_repeat_flat(l, 512));

	// the signature tells one sample apart
	uint8_t m[512];
	memcpy(m, l, sizeof(m));
	m[300]++;
	CHECK(q1_repeat_sig(l, 512) != q1_repeat_sig(m, 512));
	CHECK(q1_repeat_sig(l, 512) == q1_repeat_sig(l, 512));

	if (fails) {
		fprintf(stderr, "repeat: %d checks failed\n", fails);
		return 1;
	}
	printf("repeat: all checks passed\n");
	return 0;
}
