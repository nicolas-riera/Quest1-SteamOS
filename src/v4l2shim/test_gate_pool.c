// Unit test of quest1_gate_pool.h: slots handed out from the top until given back, reused first, -1 when all are in
// use, and the count of slots in use and its peak. Build: gcc -std=gnu11 -O2 test_gate_pool.c -o test_gate_pool
#include "quest1_gate_pool.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

enum { CAP = 4096 };

int main(void)
{
	static int link[CAP];
	struct q1_pool p;
	memset(link, 0x55, sizeof(link)); // nothing may be read from a link never written
	q1_pool_init(&p, link, CAP);

	// fresh slots come in order, and their links stay unwritten
	for (int i = 0; i < 10; i++)
		CHECK(q1_pool_take(&p) == i);
	for (int i = 0; i < CAP; i++)
		CHECK(link[i] == 0x55555555);
	CHECK(p.used == 10 && p.peak == 10);

	// slots given back are reused first, the last given back first
	q1_pool_give(&p, 3);
	q1_pool_give(&p, 7);
	CHECK(p.used == 8 && p.peak == 10);
	CHECK(q1_pool_take(&p) == 7);
	CHECK(q1_pool_take(&p) == 3);
	CHECK(q1_pool_take(&p) == 10); // then fresh again
	CHECK(p.used == 11 && p.peak == 11);

	// every slot once, then none
	int got = 11;
	while (q1_pool_take(&p) >= 0)
		got++;
	CHECK(got == CAP);
	CHECK(q1_pool_take(&p) == -1);
	CHECK(p.used == CAP && p.peak == CAP);

	// all given back in a scrambled order: each comes back exactly once
	static unsigned char seen[CAP];
	for (int i = 0; i < CAP; i++)
		q1_pool_give(&p, (i * 1237) % CAP); // 1237 is prime to 4096: a permutation
	CHECK(p.used == 0 && p.peak == CAP);
	for (int i = 0; i < CAP; i++) {
		int s = q1_pool_take(&p);
		CHECK(s >= 0 && s < CAP);
		if (s >= 0 && s < CAP) {
			CHECK(!seen[s]);
			seen[s] = 1;
		}
	}
	CHECK(q1_pool_take(&p) == -1);

	// a pool of 0 slots hands out none
	struct q1_pool z;
	q1_pool_init(&z, link, 0);
	CHECK(q1_pool_take(&z) == -1);

	if (fails) {
		fprintf(stderr, "gate pool: %d checks failed\n", fails);
		return 1;
	}
	printf("gate pool: all checks passed\n");
	return 0;
}
