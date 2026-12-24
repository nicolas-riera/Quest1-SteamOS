// quest1_layoutbind.h: which bindings each pipeline layout gives to which stages, as the rewrite of a pipeline that the driver
// refused needs them (quest1_compat_pipelines.c). Tested by test_layoutbind.c.
//
// 2026-12-24: these were two rings of 1024. vrcompositor makes ~60 set layouts with each stream's pipelines, so after ~17 streams an old
// layout was gone from them, and one that is not known counts as having everything: a pipeline made late with it would have been
// refused again, and vrcompositor would have crashed (as on 2026-11-20, for another reason). Nothing leaves them now but what is
// destroyed. A pipeline layout keeps what its set layouts said, which may be destroyed before it and their handles used again.
#ifndef QUEST1_LAYOUTBIND_H
#define QUEST1_LAYOUTBIND_H

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#define QLB_HASH 256
#define QLB_SETS 8

//! A set layout's bindings and their stages, shared by the pipeline layouts made with it.
struct qlb_set
{
	unsigned refs;
	uint32_t n;
	struct { uint32_t binding, stages; } b[];
};

struct qlb_entry
{
	uint64_t h;
	struct qlb_entry *next;
	uint32_t n;                //!< of a pipeline layout: its sets
	struct qlb_set *s[QLB_SETS]; //!< (a set layout: s[0]. NULL: not known)
};

struct qlb_table
{
	struct qlb_entry *head[QLB_HASH];
	unsigned count;
};

static inline struct qlb_entry **qlb_at(struct qlb_table *t, uint64_t h)
{
	struct qlb_entry **p = &t->head[((unsigned)((h >> 4) * 2654435761u) >> 16) % QLB_HASH];
	while (*p && (*p)->h != h)
		p = &(*p)->next;
	return p;
}

static inline struct qlb_set *qlb_set_new(uint32_t n)
{
	struct qlb_set *s = calloc(1, sizeof(*s) + n * sizeof(s->b[0]));
	if (s) {
		s->refs = 1;
		s->n = n;
	}
	return s;
}

static inline void qlb_unref(struct qlb_set *s)
{
	if (s && !--s->refs)
		free(s);
}

static inline void qlb_del(struct qlb_table *t, uint64_t h)
{
	struct qlb_entry **p = qlb_at(t, h), *e = *p;
	if (!e)
		return;
	*p = e->next;
	t->count--;
	for (uint32_t i = 0; i < QLB_SETS; i++)
		qlb_unref(e->s[i]);
	free(e);
}

//! An empty entry for h, in place of an older one: the driver gives a destroyed layout's handle to a new one. NULL: no memory.
static inline struct qlb_entry *qlb_put(struct qlb_table *t, uint64_t h)
{
	qlb_del(t, h);
	struct qlb_entry **p = qlb_at(t, h), *e = calloc(1, sizeof(*e));
	if (e) {
		e->h = h;
		*p = e;
		t->count++;
	}
	return e;
}

//! The pipeline layout h, made with these set layouts.
static inline void qlb_pipe(struct qlb_table *pipes, struct qlb_table *sets, uint64_t h, uint32_t n, const uint64_t *handles)
{
	struct qlb_entry *e = n <= QLB_SETS ? qlb_put(pipes, h) : NULL;
	if (!e) {
		qlb_del(pipes, h);
		return;
	}
	e->n = n;
	for (uint32_t i = 0; i < n; i++) {
		const struct qlb_entry *s = *qlb_at(sets, handles[i]);
		if (s && s->s[0]) {
			e->s[i] = s->s[0];
			e->s[i]->refs++;
		}
	}
}

//! Whether the pipeline layout gives (set, binding) to the stage; true when it is not known.
static inline bool qlb_has(struct qlb_table *pipes, uint64_t h, uint32_t set, uint32_t binding, uint32_t stage)
{
	const struct qlb_entry *e = h ? *qlb_at(pipes, h) : NULL;
	if (!e)
		return true;
	if (set >= e->n)
		return false;
	const struct qlb_set *s = e->s[set];
	for (uint32_t k = 0; s && k < s->n; k++)
		if (s->b[k].binding == binding)
			return (s->b[k].stages & stage) != 0;
	return !s;
}

#endif
