// Unit test of quest1_rate.h: the display mode vrcompositor names at each present, and the panels' rates as they are told to it.
// Build: gcc -std=gnu11 -O2 test_rate.c -o test_rate -I../monado/src/xrt/compositor/main
#include <math.h>
#include <stdio.h>

#include "../monado/src/xrt/compositor/main/quest1_direct_proto.h"
#include "quest1_rate.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("%s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

int main(void)
{
	// as 2.19.3 chains it: the mode first, then the present's id
	struct { uint32_t sType; const void *pNext; uint32_t n; const uint64_t *ids; } id = {1000294000u, NULL, 1, NULL};
	struct q1_present_mode_info mode = {Q1_STYPE_PRESENT_MODE, &id, 0x51d1500f};
	CHECK(q1_present_mode(&mode) == 0x51d1500f);
	mode.pNext = NULL;
	id.pNext = &mode;
	CHECK(q1_present_mode(&id) == 0x51d1500f);
	id.pNext = NULL;
	CHECK(q1_present_mode(&id) == 0);
	CHECK(q1_present_mode(NULL) == 0);

	// measured where the panels run at it, worked out where they do not
	CHECK(q1d_rate_mhz(72, 13925000) == 71813);
	CHECK(fabs(q1d_rate_mhz(90, 13925000) - 89773.0) < 2);
	CHECK(q1d_rate_mhz(90, 11140000) == 89767);
	CHECK(fabs(q1d_rate_mhz(72, 11140000) - 71819.0) < 2);
	CHECK(fabs(q1d_rate_mhz(72, 0) - 71819.0) < 2);
	// vrcompositor takes a rate within 0.1 Hz of one in the list (0x8b4d4): whichever rate SteamVR started at, the one it
	// has saved is still found
	for (int64_t off = -10000; off <= 10000; off += 1000) {
		CHECK(fabs((double)q1d_rate_mhz(72, 13924000 + off) - q1d_rate_mhz(72, 11139200)) < 100);
		CHECK(fabs((double)q1d_rate_mhz(90, 11139200 + off) - q1d_rate_mhz(90, 13924000)) < 100);
	}
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
