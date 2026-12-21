// quest1_sameupdate.h: whether a vkCmdUpdateBuffer writes what its buffer already holds (quest1_sameupdate.c).
//
// No Vulkan in here: test_sameupdate.c checks it on the PC (tests/test_native.py). The caller holds its own lock.
//
// A buffer's contents follow the order its command buffers are submitted in, not the order they are recorded in. So an
// update is only known to be in the buffer once the command buffer it was recorded in has been submitted ("settled"),
// or for later commands of that same command buffer. What cannot be followed is never skipped:
//  - a command buffer begun again without having been submitted: its updates are forgotten;
//  - two unsubmitted command buffers that both write a buffer: either may come last, that buffer is given up;
//  - a write the layer does not see the data of (a copy, a fill): the contents are unknown until the next update.
#ifndef QUEST1_SAMEUPDATE_H
#define QUEST1_SAMEUPDATE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SU_HASH 256
#define SU_DATA_MAX (64 * 1024)        // vkCmdUpdateBuffer's own limit
#define SU_TOTAL_MAX (4 * 1024 * 1024) // all the copies kept

struct su_buf
{
	uint64_t buf;
	struct su_buf *next;
	uint8_t *data;      //!< what the last update wrote at off, size bytes
	uint32_t cap;
	uint64_t off, size; //!< size 0: contents unknown
	uint64_t writer;    //!< the command buffer it was recorded in
	bool settled;       //!< and that recording has been submitted (writer 0: long ago)
	bool given_up;
};

struct su
{
	struct su_buf *h[SU_HASH];
	uint64_t total; //!< bytes of the copies
};

static inline unsigned su_hash(uint64_t b) { return (unsigned)((b >> 4) * 2654435761u >> 8) % SU_HASH; }

static inline struct su_buf *su_find(const struct su *s, uint64_t buf)
{
	for (struct su_buf *e = s->h[su_hash(buf)]; e; e = e->next)
		if (e->buf == buf)
			return e;
	return NULL;
}

//! The buffer is destroyed.
static inline void su_forget(struct su *s, uint64_t buf)
{
	for (struct su_buf **p = &s->h[su_hash(buf)]; *p; p = &(*p)->next)
		if ((*p)->buf == buf) {
			struct su_buf *e = *p;
			*p = e->next;
			s->total -= e->cap;
			free(e->data);
			free(e);
			return;
		}
}

//! A buffer that only vkCmdUpdateBuffer and the commands given to su_unknown write.
static inline void su_track(struct su *s, uint64_t buf)
{
	su_forget(s, buf); // a handle used again
	struct su_buf *e = calloc(1, sizeof(*e));
	if (!e)
		return;
	e->buf = buf;
	e->next = s->h[su_hash(buf)];
	s->h[su_hash(buf)] = e;
}

//! Whether another command buffer than cb wrote e last and is not submitted yet: which of the two comes last is not known.
static inline bool su_contested(const struct su_buf *e, uint64_t cb) { return e->writer && !e->settled && e->writer != cb; }

//! A write recorded in cb whose data is not known.
static inline void su_unknown(struct su *s, uint64_t cb, uint64_t buf)
{
	struct su_buf *e = su_find(s, buf);
	if (!e)
		return;
	if (su_contested(e, cb))
		e->given_up = true;
	e->size = 0;
	e->writer = cb;
	e->settled = false;
}

//! vkCmdUpdateBuffer recorded in cb: true when the buffer already holds these bytes there (nothing to record).
//! Otherwise the update is noted as cb's.
static inline bool su_update(struct su *s, uint64_t cb, uint64_t buf, uint64_t off, uint64_t size, const void *data)
{
	struct su_buf *e = su_find(s, buf);
	if (!e || e->given_up)
		return false;
	if (su_contested(e, cb)) {
		e->given_up = true;
		return false;
	}
	if (size && e->off == off && e->size == size && memcmp(e->data, data, size) == 0)
		return true;
	if (size > e->cap) {
		uint8_t *p = size <= SU_DATA_MAX && s->total + size - e->cap <= SU_TOTAL_MAX ? realloc(e->data, size) : NULL;
		if (!p) {
			su_unknown(s, cb, buf);
			return false;
		}
		s->total += size - e->cap;
		e->data = p;
		e->cap = (uint32_t)size;
	}
	memcpy(e->data, data, size); // (only the last range written is kept)
	e->off = off;
	e->size = size;
	e->writer = cb;
	e->settled = false;
	return false;
}

//! cb is submitted.
static inline void su_submitted(struct su *s, uint64_t cb)
{
	for (unsigned i = 0; i < SU_HASH; i++)
		for (struct su_buf *e = s->h[i]; e; e = e->next)
			if (e->writer == cb)
				e->settled = true;
}

//! cb is begun again, or freed: what it recorded and never submitted never happens.
static inline void su_begun(struct su *s, uint64_t cb)
{
	for (unsigned i = 0; i < SU_HASH; i++)
		for (struct su_buf *e = s->h[i]; e; e = e->next)
			if (e->writer == cb) {
				if (!e->settled)
					e->size = 0;
				e->settled = true;
				e->writer = 0; // cb's next recording is another one
			}
}

#endif
