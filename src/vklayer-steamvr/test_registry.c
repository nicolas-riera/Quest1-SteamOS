// test_registry.c: quest1_registry.h, the layer's tables of live instances and devices (issue #74). With the old
// fixed table of 8, the 9th instance was never recorded and its lookups failed. Exits 0 when every check passes.
// Built and run by tests/test_native.py.
#include <stdio.h>

#include "quest1_registry.h"

static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL line %d: %s\n", __LINE__, #c); \
			failed = 1; \
		} \
	} while (0)

static int has(const struct q1_registry *r, const void *p)
{
	for (int i = 0; i < r->cap; i++)
		if (q1_reg_at(r, i) == p)
			return 1;
	return 0;
}

int main(void)
{
	static int obj[100];
	struct q1_registry r = {0};

	// a Steam session with many SteamVR restarts: two instances a connection, none ever destroyed
	for (int i = 0; i < 40; i++)
		CHECK(q1_reg_add(&r, &obj[i]) == 0);
	CHECK(r.live == 40);
	for (int i = 0; i < 40; i++)
		CHECK(has(&r, &obj[i]));

	// some destroyed: they are gone, the others stay
	for (int i = 0; i < 40; i += 3)
		CHECK(q1_reg_del(&r, &obj[i]) == 0);
	CHECK(r.live == 26);
	for (int i = 0; i < 40; i++)
		CHECK(has(&r, &obj[i]) == (i % 3 != 0));
	CHECK(q1_reg_del(&r, &obj[0]) == -1); // twice
	CHECK(q1_reg_del(&r, &obj[99]) == -1); // never recorded
	CHECK(r.live == 26);

	// new ones reuse the holes before the table grows
	int cap = r.cap;
	for (int i = 50; i < 64; i++)
		CHECK(q1_reg_add(&r, &obj[i]) == 0);
	CHECK(r.cap == cap);
	CHECK(r.live == 40);
	for (int i = 50; i < 64; i++)
		CHECK(has(&r, &obj[i]));

	// and it grows again when full
	for (int i = 64; i < 90; i++)
		CHECK(q1_reg_add(&r, &obj[i]) == 0);
	CHECK(r.live == 66);
	CHECK(has(&r, &obj[89]) && has(&r, &obj[1]));

	free(r.slot);
	if (!failed)
		printf("registry: all checks passed\n");
	return failed;
}
