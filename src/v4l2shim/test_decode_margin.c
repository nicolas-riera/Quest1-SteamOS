// Unit test of quest1_decode_margin.h. Build: gcc -std=gnu11 -O2 test_decode_margin.c -o test_decode_margin
#include "quest1_decode_margin.h"
#include <stdio.h>

static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			failed++; \
			printf("FAILED line %d: %s\n", __LINE__, #c); \
		} \
	} while (0)

int main(void)
{
	const uint32_t m = Q1_DECODE_MARGIN_US;
	// a picture decoded 2 ms before the message, at any time of a clock that wraps every 71 minutes
	for (uint64_t now = 1; now < 1ull << 32; now += 77777777)
		CHECK(q1_decode_end((uint32_t)now - 2000, (uint32_t)now) == (uint32_t)now - 2000 + m || (uint32_t)now == 2000);
	CHECK(q1_decode_end(0xfffff000u, 0x200u) == 0xfffff000u + m); // across the wrap
	CHECK(q1_decode_end((uint32_t)-m, 100) != 0);                 // 0 would say "none"
	// not a time of a decoding: left alone, whatever the message is after an update of SteamVR
	CHECK(q1_decode_end(0, 1000000) == 0);
	CHECK(q1_decode_end(1, 1000000) == 1);
	CHECK(q1_decode_end(1000001, 1000000) == 1000001);
	CHECK(q1_decode_end(1000000 - 200001, 1000000) == 1000000 - 200001);
	CHECK(q1_decode_end(1024500, 1000000) == 1024500); // when it will be seen (+20 of the same message)
	CHECK(q1_decode_end(0x3f800000u, 1000000) == 0x3f800000u);
	printf(failed ? "%d failed\n" : "ok\n", failed);
	return failed != 0;
}
