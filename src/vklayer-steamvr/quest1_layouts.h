// quest1_layouts.h: the descriptor set layouts an app made, as the render pass merge (quest1_rpmerge.c) needs them to
// copy a set. Tested by test_layouts.c.
//
// 2026-12-22: this was a ring of 256. vrcompositor makes ~60 layouts with each stream's pipelines, so after a few
// streams (465 made) the ring had overwritten the ones its every draw still used: no set could be copied any more, and
// each draw split its pass (0 -> 38000 splits in 5 s). A frame with the dashboard over a stream went over the GPU's
// budget, 71 -> 50-60 fps, until SteamVR was restarted. The table grows now, and nothing leaves it but what is deleted.
#ifndef QUEST1_LAYOUTS_H
#define QUEST1_LAYOUTS_H

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define QL_BINDINGS 32
#define QL_HASH 256

struct ql_layout
{
	uint64_t l;
	uint32_t n;
	struct
	{
		uint32_t binding, count;
		int type;
	} b[QL_BINDINGS];
	unsigned sets; //!< descriptor sets made with it (quest1_sets.h)
	bool gone;     //!< the app has destroyed it, they keep it
	struct ql_layout *next;
};

struct ql_table
{
	struct ql_layout *head[QL_HASH];
	unsigned count;
};

static inline unsigned ql_hash(uint64_t l) { return ((unsigned)((l >> 4) * 2654435761u) >> 16) % QL_HASH; }

static inline struct ql_layout *ql_find(const struct ql_table *t, uint64_t l)
{
	for (struct ql_layout *e = t->head[ql_hash(l)]; e; e = e->next)
		if (e->l == l)
			return e;
	return NULL;
}

//! The entry of l, emptied: a new one, or the one of a handle used again. NULL: no memory.
static inline struct ql_layout *ql_put(struct ql_table *t, uint64_t l)
{
	struct ql_layout *e = ql_find(t, l);
	if (!e) {
		e = calloc(1, sizeof(*e));
		if (!e)
			return NULL;
		e->next = t->head[ql_hash(l)];
		t->head[ql_hash(l)] = e;
		t->count++;
	}
	struct ql_layout *next = e->next;
	const unsigned sets = e->sets;
	memset(e, 0, sizeof(*e));
	e->l = l;
	e->next = next;
	e->sets = sets;
	return e;
}

//! Out of the table, not freed.
static inline void ql_take(struct ql_table *t, struct ql_layout *e)
{
	for (struct ql_layout **p = &t->head[ql_hash(e->l)]; *p; p = &(*p)->next)
		if (*p == e) {
			*p = e->next;
			t->count--;
			return;
		}
}

static inline void ql_del(struct ql_table *t, uint64_t l)
{
	struct ql_layout *e = ql_find(t, l);
	if (!e || e->sets) // (they point to it)
		return;
	ql_take(t, e);
	free(e);
}

#endif
