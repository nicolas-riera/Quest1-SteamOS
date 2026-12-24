// Unit test of quest1_sets.h: the sets of every frame stay known however many streams come and go, and what goes leaves nothing.
// Build: gcc -std=gnu11 -O2 test_sets.c -o test_sets
#include "quest1_sets.h"

#include <stdio.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
			fails++; \
		} \
	} while (0)

struct rec
{
	struct qt_set t;
	int mine;
};

static struct qt_table t;
static unsigned destroyed;

static void bury(struct ql_layout *dead)
{
	while (dead) {
		struct ql_layout *next = dead->next;
		CHECK(dead->gone && !dead->sets && !ql_find(&t.layouts, dead->l));
		free(dead);
		destroyed++;
		dead = next;
	}
}

static struct rec *put(uint64_t s, uint64_t pool, uint64_t layout)
{
	struct ql_layout *dead = NULL;
	struct rec *r = (struct rec *)qt_put(&t, s, pool, layout, sizeof(*r), &dead);
	bury(dead);
	CHECK(r && r->t.s == s && !r->mine);
	return r;
}

static void pool_gone(uint64_t pool, bool all)
{
	struct ql_layout *dead = NULL;
	qt_pool_gone(&t, pool, all, &dead);
	bury(dead);
}

static unsigned spares(void)
{
	unsigned n = 0;
	for (const struct qt_set *e = t.spare; e; e = e->next)
		n++;
	return n;
}

int main(void)
{
	enum { BASE = 200, STREAM = 25 };
	uint64_t at = 0x7a00000000ull, base[BASE];
	unsigned rnd = 1;
#define HANDLE() (at += 16 * (1 + (rnd = rnd * 1103515245u + 12345u, rnd >> 16) % 4096))
	const uint64_t l0 = HANDLE();
	ql_put(&t.layouts, l0)->n = 1;
	for (int i = 0; i < BASE; i++)
		put(base[i] = HANDLE(), 0x1000, l0)->mine = i + 1;

	// a day of streams: each makes its layouts, a pool and sets, and destroys the layouts first
	for (int s = 0; s < 1000; s++) {
		const uint64_t pool = HANDLE();
		uint64_t set[STREAM], l[STREAM];
		for (int i = 0; i < STREAM; i++) {
			ql_put(&t.layouts, l[i] = HANDLE())->n = 2;
			put(set[i] = HANDLE(), pool, l[i])->mine = -1;
			CHECK(!qt_layout_gone(&t, l[i])); // its set may still be copied
		}
		for (int i = 0; i < STREAM; i++) {
			const struct qt_set *e = qt_find(&t, set[i]);
			CHECK(e && e->layout && e->layout->l == l[i] && e->layout->n == 2);
		}
		if (s % 2) { // a pool reset, and used again
			pool_gone(pool, false);
			CHECK(!qt_find(&t, set[0]) && t.count == BASE);
			put(set[1], pool, l0);
		}
		pool_gone(pool, true);
		CHECK(t.count == BASE && t.layouts.count == 1);
	}
	CHECK(destroyed == 1000 * STREAM);
	for (int i = 0; i < BASE; i++) {
		const struct rec *r = (const struct rec *)qt_find(&t, base[i]);
		CHECK(r && r->mine == i + 1 && r->t.layout && r->t.layout->l == l0);
	}
	CHECK(spares() == STREAM); // the records are used again
	unsigned pools = 0;
	for (int i = 0; i < QT_POOLS; i++)
		for (const struct qt_pool *p = t.pool[i]; p; p = p->next)
			pools++;
	CHECK(pools == 1);

	// streams that never destroy their pools: the first sets stay known all the same
	for (int s = 0; s < 1000 * STREAM; s++)
		put(HANDLE(), 0x2000, 0);
	for (int i = 0; i < BASE; i++)
		CHECK(qt_find(&t, base[i]));
	CHECK(!qt_find(&t, at)->layout); // of a layout that is not known

	// a handle given again by another pool is the new set only, and goes with that pool
	put(base[3], 0x3000, l0);
	pool_gone(0x1000, true);
	CHECK(!qt_find(&t, base[2]) && qt_find(&t, base[3]));
	CHECK(!qt_layout_gone(&t, l0));
	// one set freed alone, the last of its layout
	struct ql_layout *dead = NULL;
	qt_drop(&t, qt_find(&t, base[3]), &dead);
	CHECK(dead && dead->l == l0);
	bury(dead);
	pool_gone(0x3000, true);
	pool_gone(0x4000, true); // one that is not known
	ql_put(&t.layouts, l0);
	CHECK(qt_layout_gone(&t, l0) && !t.layouts.count && qt_layout_gone(&t, l0));
	if (!fails)
		puts("ok");
	return fails != 0;
}
