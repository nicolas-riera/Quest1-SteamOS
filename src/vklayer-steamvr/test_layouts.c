// Unit test of quest1_layouts.h: a layout stays known however many are made after it.
// Build: gcc -std=gnu11 -O2 test_layouts.c -o test_layouts
#include "quest1_layouts.h"

#include <stdio.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
			fails++; \
		} \
	} while (0)

int main(void)
{
	static struct ql_table t;
	// the first layouts, used by every frame, then what 100 streams make
	for (uint64_t i = 1; i <= 6000; i++) {
		struct ql_layout *e = ql_put(&t, i * 0x40);
		CHECK(e && !e->n);
		e->n = 1;
		e->b[0].binding = (uint32_t)i;
	}
	CHECK(t.count == 6000);
	for (uint64_t i = 1; i <= 6000; i++) {
		const struct ql_layout *e = ql_find(&t, i * 0x40);
		CHECK(e && e->n == 1 && e->b[0].binding == i);
	}
	// a handle the driver gives again holds the new layout only
	struct ql_layout *e = ql_put(&t, 0x40);
	CHECK(e && e->n == 0 && t.count == 6000);
	// one destroyed: gone, its neighbours stay
	ql_del(&t, 0x80);
	ql_del(&t, 0x80);
	CHECK(!ql_find(&t, 0x80) && t.count == 5999);
	CHECK(ql_find(&t, 0x40) && ql_find(&t, 0xc0));
	if (!fails)
		puts("ok");
	return fails != 0;
}
