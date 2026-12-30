// A texture that a client's thread gives back is given back by the render thread, when its turn comes (texhold.c, issue #292). Tested by
// test_release_turn.c.
//
// vrcompositor 2.19.3: the renderer's ReleaseTexture (+0x2deaa0, slot 31 of its vtable) takes the texture out of the renderer's lists, among them a
// vector of 392-byte elements, and takes no lock. The render thread is in it for the overlays' pictures as the thread that serves a client
// (+0x76f58) comes in for that client's: one of them then moves what the other has just taken away. Read in a core of 2026-12-28, as a Quest
// game started: element 170 of the 170 that were left taken out, a move of 2^64 - 392 bytes; the client's thread had been there an instant before.
#ifndef RELEASE_TURN_H
#define RELEASE_TURN_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "shared_objects.h"

#define TEXTURE_KEPT 0xdc  //!< an int in the texture: 1, and ReleaseTexture leaves it alone
#define RELEASE_SLOT 31
#define RELEASE_AT 0x2ac   //!< from ReleaseTexture's start to where its operator delete returns
#define INSN_LDR_X6_LIST 0xf948c386u //!< ldr x6, [x28, #4480], 4 instructions after that: x28 is the renderer
#define VTABLE_BEFORE 32   //!< words copied before the vtable's address point (offsets of virtual bases, type info)
#define VTABLE_SLOTS 256
#define TURN_WAITING 4096

typedef void (*release_fn)(void *renderer, void **texture);

struct release_turn {
	pthread_mutex_t lock;
	void *renderer;
	release_fn release; //!< the renderer's own
	unsigned n; //!< written with the lock held, looked at without it
	void *waiting[TURN_WAITING];
	uintptr_t vtable[VTABLE_BEFORE + VTABLE_SLOTS];
};

static inline int32_t texture_int(const void *texture, unsigned at)
{
	int32_t v;
	memcpy(&v, (const char *)texture + at, sizeof(v));
	return v;
}

//! Whether the operator delete that returns to ra is this renderer's ReleaseTexture as it was read; then its start.
static inline const char *release_start(const uint32_t *ra, const void *renderer, uintptr_t data_lo, uintptr_t data_hi)
{
	uintptr_t vtable, slot;
	if (ra[4] != INSN_LDR_X6_LIST || !renderer || ((uintptr_t)renderer & 7))
		return NULL;
	memcpy(&vtable, renderer, sizeof(vtable));
	if ((vtable & 7) || vtable < data_lo || vtable + (RELEASE_SLOT + 1) * sizeof(slot) > data_hi)
		return NULL;
	memcpy(&slot, (const uintptr_t *)vtable + RELEASE_SLOT, sizeof(slot));
	return slot + RELEASE_AT == (uintptr_t)ra ? (const char *)slot : NULL;
}

//! The renderer gets a copy of its vtable with `release` in the place of its ReleaseTexture. Nothing of the program is changed.
static inline void turn_take(struct release_turn *t, void *renderer, release_fn own, release_fn release, uintptr_t data_lo, uintptr_t data_hi)
{
	uintptr_t from;
	memcpy(&from, renderer, sizeof(from));
	for (int i = 0; i < VTABLE_BEFORE + VTABLE_SLOTS; i++) {
		const uintptr_t at = from + (uintptr_t)((i - VTABLE_BEFORE) * (int)sizeof(uintptr_t));
		t->vtable[i] = at >= data_lo && at + sizeof(uintptr_t) <= data_hi ? *(const uintptr_t *)at : 0;
	}
	t->vtable[VTABLE_BEFORE + RELEASE_SLOT] = (uintptr_t)release;
	t->renderer = renderer;
	t->release = own;
	__atomic_store_n((uintptr_t *)renderer, (uintptr_t)&t->vtable[VTABLE_BEFORE], __ATOMIC_RELEASE);
}

//! On another thread than the render thread: true when the release waits for its turn. As in the renderer's own, the caller's pointer is cleared
//! only when no reference is left once the turn has come.
static inline bool turn_wait(struct release_turn *t, void **texture)
{
	void *p = *texture;
	if (!p)
		return true;
	pthread_mutex_lock(&t->lock);
	const bool room = t->n < TURN_WAITING;
	if (room) {
		int before = 0;
		for (unsigned i = 0; i < t->n; i++)
			before += t->waiting[i] == p;
		t->waiting[t->n] = p;
		__atomic_store_n(&t->n, t->n + 1, __ATOMIC_RELEASE);
		if (texture_int(p, TEXTURE_KEPT) != 1 && texture_int(p, TEXTURE_REFS) - before == 1)
			*texture = NULL;
	}
	pthread_mutex_unlock(&t->lock);
	return room;
}

//! On the render thread, outside of the renderer's own work: what waits is given back, in the order it came. How many.
static inline unsigned turn_come(struct release_turn *t)
{
	unsigned done = 0;
	void *some[64];
	while (__atomic_load_n(&t->n, __ATOMIC_ACQUIRE)) {
		pthread_mutex_lock(&t->lock);
		const unsigned n = t->n < 64 ? t->n : 64;
		memcpy(some, t->waiting, n * sizeof(*some));
		memmove(t->waiting, t->waiting + n, (t->n - n) * sizeof(*some));
		__atomic_store_n(&t->n, t->n - n, __ATOMIC_RELEASE);
		pthread_mutex_unlock(&t->lock);
		for (unsigned i = 0; i < n; i++)
			t->release(t->renderer, &some[i]);
		done += n;
	}
	return done;
}

#endif
