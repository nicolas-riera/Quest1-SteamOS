// quest1_gate_pool.h: the slots of the vrlink gate's held datagrams (quest1_vrlink.c), handed out without touching a
// slot's memory before it is first used.
//
// 2026-12-18: the gate held at most 1536 datagrams. Worn in a heavy VRChat world, with the PC's datagrams of ~1040
// bytes, that was ~1.5 MB, while a keyframe there is 1-2 MB and the frames that wait behind it need room too. The pool
// ran out 8 times in 8 minutes; each time the gate dropped the frame and asked for a keyframe, which came 170-230 ms
// later: a picture freeze with nothing lost on the air (docs/streaming.md). The pool is now larger, and so that its
// pages cost memory only once a burst needs them, a slot never used is taken from the top (fresh), not from a free
// list built over every slot at the start (that wrote every slot's link, so every page).
//
// No system headers needed; tests/test_native.py builds test_gate_pool.c on the PC. The caller holds its own lock.
#ifndef QUEST1_GATE_POOL_H
#define QUEST1_GATE_POOL_H

struct q1_pool
{
	int *link; //!< cap entries: the free list's next slot, written only for slots given back
	int cap;
	int head; //!< the free list (slots given back), -1 when empty
	int fresh; //!< slots from here on were never handed out
	int used, peak;
};

static inline void q1_pool_init(struct q1_pool *p, int *link, int cap)
{
	p->link = link;
	p->cap = cap;
	p->head = -1;
	p->fresh = 0;
	p->used = p->peak = 0;
}

/// A free slot, or -1 when all cap are in use. Slots given back are reused first.
static inline int q1_pool_take(struct q1_pool *p)
{
	int i;
	if (p->head >= 0) {
		i = p->head;
		p->head = p->link[i];
	} else if (p->fresh < p->cap) {
		i = p->fresh++;
	} else {
		return -1;
	}
	if (++p->used > p->peak)
		p->peak = p->used;
	return i;
}

/// Slot i (taken from this pool and not given back since) is free again.
static inline void q1_pool_give(struct q1_pool *p, int i)
{
	p->link[i] = p->head;
	p->head = i;
	p->used--;
}

#endif
