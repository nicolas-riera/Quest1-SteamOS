// quest1_vrlink_rates.h: the PC is told the one rate the panels run at.
#include "quest1_vrlink_rates.h"

#include <stdio.h>

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

int main(void)
{
	float two[2] = {71.819f, 89.773f};
	CHECK(q1_rates_told(two, sizeof(two), 71.82f) == 4 && two[0] == 71.819f);
	two[0] = 71.819f;
	CHECK(q1_rates_told(two, sizeof(two), 89.775f) == 4 && two[0] == 89.773f);
	// one rate, or a rate that is none of them, or not known: as SteamVR gave it
	float one[1] = {71.819f};
	CHECK(q1_rates_told(one, sizeof(one), 89.8f) == 4 && one[0] == 71.819f);
	float other[2] = {71.819f, 89.773f};
	CHECK(q1_rates_told(other, sizeof(other), 0) == 8 && other[0] == 71.819f && other[1] == 89.773f);
	CHECK(q1_rates_told(other, sizeof(other), 120) == 8 && other[0] == 71.819f);
	CHECK(q1_rates_told(NULL, 0, 90) == 0);
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
