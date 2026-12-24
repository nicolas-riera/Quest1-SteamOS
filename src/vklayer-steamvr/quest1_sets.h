// quest1_sets.h: the descriptor sets an app has, as the render pass merge (quest1_rpmerge.c) needs them to copy one, and how long
// it needs their layouts (quest1_layouts.h). Tested by test_sets.c.
//
// 2026-12-24: this was a table of 4096 with 16 places for each set, and no set ever left it: one allocated later took the place of
// another when all 16 were taken. vrcompositor makes sets with each stream's pipelines, and its frames go on with those it made
// first. With 25 sets a stream and handles spread as a heap spreads them, one of these is written over after some 70 streams; its
// draws then end the render pass each time, as when the layouts were a ring (2026-12-22, 71 -> 50-60 fps until SteamVR restarts).
// Sets gone also kept their layouts from being destroyed, for good. The table grows now, and a set leaves it when it is freed or
// its pool is reset or destroyed; the last one of a layout that the app destroyed meanwhile takes that along.
#ifndef QUEST1_SETS_H
#define QUEST1_SETS_H

#include "quest1_layouts.h"

#include <stdbool.h>

#define QT_HASH 4096
#define QT_POOLS 64

//! The start of the caller's own record of a set
struct qt_set
{
	uint64_t s;
	struct ql_layout *layout; //!< NULL: not known
	struct qt_set *next, **prev;           //!< in its bucket
	struct qt_set *pool_next, **pool_prev; //!< among its pool's
};

struct qt_pool
{
	uint64_t pool;
	struct qt_set *first;
	struct qt_pool *next;
};

struct qt_table
{
	struct qt_set *set[QT_HASH];
	struct qt_pool *pool[QT_POOLS];
	struct qt_set *spare; //!< records of sets that are gone, for the next ones (by `next`)
	unsigned count;
	struct ql_table layouts;
};

static inline unsigned qt_hash(uint64_t h) { return (unsigned)((h >> 4) * 2654435761u) >> 16; }

static inline struct qt_set *qt_find(const struct qt_table *t, uint64_t s)
{
	for (struct qt_set *e = t->set[qt_hash(s) % QT_HASH]; e; e = e->next)
		if (e->s == s)
			return e;
	return NULL;
}

//! The set is gone. A layout to destroy with it is put at the head of *dead (by `next`; the caller frees the entry).
static inline void qt_drop(struct qt_table *t, struct qt_set *e, struct ql_layout **dead)
{
	if ((*e->prev = e->next))
		e->next->prev = e->prev;
	if ((*e->pool_prev = e->pool_next))
		e->pool_next->pool_prev = e->pool_prev;
	struct ql_layout *l = e->layout;
	if (l && --l->sets == 0 && l->gone) {
		ql_take(&t->layouts, l);
		l->next = *dead;
		*dead = l;
	}
	e->next = t->spare;
	t->spare = e;
	t->count--;
}

//! The record (size bytes, a struct qt_set first, the rest zero) of a set just allocated from `pool`. NULL: no memory.
static inline struct qt_set *qt_put(struct qt_table *t, uint64_t s, uint64_t pool, uint64_t layout, size_t size, struct ql_layout **dead)
{
	struct qt_set *e = qt_find(t, s);
	if (e) // a handle used again, its pool's end not seen
		qt_drop(t, e, dead);
	struct qt_pool **pp = &t->pool[qt_hash(pool) % QT_POOLS], *p = *pp;
	while (p && p->pool != pool)
		p = p->next;
	if (!p) {
		if (!(p = calloc(1, sizeof(*p))))
			return NULL;
		p->pool = pool;
		p->next = *pp;
		*pp = p;
	}
	if ((e = t->spare))
		t->spare = e->next;
	else if (!(e = malloc(size)))
		return NULL;
	memset(e, 0, size);
	e->s = s;
	if ((e->layout = ql_find(&t->layouts, layout)))
		e->layout->sets++;
	struct qt_set **b = &t->set[qt_hash(s) % QT_HASH];
	if ((e->next = *b))
		e->next->prev = &e->next;
	e->prev = b;
	*b = e;
	if ((e->pool_next = p->first))
		e->pool_next->pool_prev = &e->pool_next;
	e->pool_prev = &p->first;
	p->first = e;
	t->count++;
	return e;
}

//! A pool is reset, or destroyed: its sets are gone.
static inline void qt_pool_gone(struct qt_table *t, uint64_t pool, bool destroyed, struct ql_layout **dead)
{
	for (struct qt_pool **pp = &t->pool[qt_hash(pool) % QT_POOLS]; *pp; pp = &(*pp)->next) {
		struct qt_pool *p = *pp;
		if (p->pool != pool)
			continue;
		while (p->first)
			qt_drop(t, p->first, dead);
		if (destroyed) {
			*pp = p->next;
			free(p);
		}
		return;
	}
}

//! The app destroys a layout: true to do it now. False: a set made with it may still have to be copied, which needs it; the last
//! such set gives it back (*dead).
static inline bool qt_layout_gone(struct qt_table *t, uint64_t l)
{
	struct ql_layout *e = ql_find(&t->layouts, l);
	if (e && e->sets) {
		e->gone = true;
		return false;
	}
	ql_del(&t->layouts, l);
	return true;
}

#endif
