// Unit test of quest1_rate.h: the display mode vrcompositor names at each present, and the panels' rates as they are told to it.
// Build: gcc -std=gnu11 -O2 test_rate.c -o test_rate
#include <stdio.h>
#include <stdlib.h>

#include "quest1_rate.h"

static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("%s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

int main(void)
{
	// as 2.19.3 chains it: the mode first, then the present's id
	// (of the same type here: with two types gcc -O2 may move the writes past the reads, and one build in GitHub's CI crashed)
	struct q1_present_mode_info id = {1000294000u, NULL, 1};
	struct q1_present_mode_info mode = {Q1_STYPE_PRESENT_MODE, &id, 0x51d1500f};
	CHECK(q1_present_mode(&mode) == 0x51d1500f);
	mode.pNext = NULL;
	id.pNext = &mode;
	CHECK(q1_present_mode(&id) == 0x51d1500f);
	id.pNext = NULL;
	CHECK(q1_present_mode(&id) == 0);
	CHECK(q1_present_mode(NULL) == 0);

	// the panels' real rates, 0.25 % below their names
	CHECK(q1d_rate_mhz(72) == 71818 && q1d_rate_mhz(60) == 59849 && q1d_rate_mhz(80) == 79798 && q1d_rate_mhz(90) == 89773 && q1d_rate_mhz(104) == 103738);
	// what an older version saved as it measured it is within 0.1 Hz of ours: vrcompositor takes that (0x8b4d4)
	CHECK(abs((int)q1d_rate_mhz(72) - 71816) < 100 && abs((int)q1d_rate_mhz(90) - 89805) < 100 && abs((int)q1d_rate_mhz(104) - 103715) < 100);
	// the modes: the panels' list, one mode without it, whatever an older Monado left there
	struct q1_modes m;
	q1_modes_make(&m, (uint32_t[Q1D_RATES]){72, 60, 80, 90, 104});
	CHECK(m.n == 5 && m.mhz[0] == 71818 && abs((int)m.mhz[1] - 59849) < 2 && abs((int)m.mhz[2] - 79798) < 2 && abs((int)m.mhz[3] - 89773) < 2 &&
	      abs((int)m.mhz[4] - 103737) < 2);
	CHECK(q1_modes_hz(&m, 0) == 72 && q1_modes_hz(&m, 1) == 60 && q1_modes_hz(&m, 2) == 80 && q1_modes_hz(&m, 3) == 90 && q1_modes_hz(&m, 4) == 104);
	CHECK(q1_modes_hz(&m, 5) == 0 && q1_modes_hz(&m, UINT64_MAX) == 0); // a mode that is not ours
	CHECK(q1_modes_nearest(&m, 72000) == 0 && q1_modes_nearest(&m, 60000) == 1 && q1_modes_nearest(&m, 80000) == 2 && q1_modes_nearest(&m, 90000) == 3 &&
	      q1_modes_nearest(&m, 144000) == 4);
	// AUO's panels; SteamVR's default, 90, is 72 there
	q1_modes_make(&m, (uint32_t[Q1D_RATES]){72, 60});
	CHECK(m.n == 2 && abs((int)m.mhz[0] - 71819) < 2 && m.mhz[1] == 59849 && q1_modes_nearest(&m, 90000) == 0);
	// Monado's list ends where it is not one any more
	q1_modes_make(&m, (uint32_t[Q1D_RATES]){72, 80, 90, 104, 3});
	CHECK(m.n == 4);
	q1_modes_make(&m, (uint32_t[Q1D_RATES]){72, 60, 0, 80});
	CHECK(m.n == 2);
	const uint32_t odd[][Q1D_RATES] = {{0}, {72}, {90}, {90, 104}, {72, 72}, {72, 50}, {72, 240}};
	for (unsigned i = 0; i < sizeof(odd) / sizeof(odd[0]); i++) {
		q1_modes_make(&m, odd[i]);
		CHECK(m.n == 1 && m.hz[0] == 72 && abs((int)m.mhz[0] - 71819) < 2);
	}
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
