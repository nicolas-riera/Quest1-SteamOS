// quest1_repeat.h: whether the stream picture shown is one shown a few pictures earlier (an older picture back).
//
// 2026-12-18, worn, VRChat over Steam Link VR: "it looks like it shows an old picture for one frame". No log said so:
// the layer counted frames with black holes, not pictures out of order. Each new picture's luma is already sampled
// (512 samples, qnv_dark in quest1_modifier_record.c); a signature of those samples is kept for the last 8 pictures,
// and a picture equal to one 2 or more back, while the last one differed, is an older picture shown again. Two decoded
// pictures are bit for bit the same only when they are the same picture; flat pictures (a black or one-colour screen,
// which a fade can bring back) are left out.
//
// No Vulkan in here: test_repeat.c checks it on the PC (tests/test_native.py). The caller holds its own lock.
#ifndef QUEST1_REPEAT_H
#define QUEST1_REPEAT_H

#include <stdbool.h>
#include <stdint.h>

#define Q1_REPEAT_N 8

struct q1_repeat
{
	uint64_t sig[Q1_REPEAT_N];
	unsigned n; //!< pictures pushed so far
};

//! The samples' signature (FNV-1a)
static inline uint64_t q1_repeat_sig(const uint8_t *luma, unsigned len)
{
	uint64_t h = 1469598103934665603ull;
	for (unsigned i = 0; i < len; i++)
		h = (h ^ luma[i]) * 1099511628211ull;
	return h;
}

//! Whether the samples are one flat value (within 8 levels): such pictures are not told apart
static inline bool q1_repeat_flat(const uint8_t *luma, unsigned len)
{
	uint8_t lo = 255, hi = 0;
	for (unsigned i = 0; i < len; i++) {
		lo = luma[i] < lo ? luma[i] : lo;
		hi = luma[i] > hi ? luma[i] : hi;
	}
	return len == 0 || hi - lo < 8;
}

//! A picture shown (its signature s): how many pictures back it was shown before (2 or more) while the last one
//! differed, else 0. The same picture as the last one is not pushed again.
static inline int q1_repeat_push(struct q1_repeat *r, uint64_t s)
{
	if (r->n && r->sig[(r->n - 1) % Q1_REPEAT_N] == s)
		return 0;
	int back = 0;
	for (unsigned k = 2; k <= r->n && k <= Q1_REPEAT_N; k++) {
		if (r->sig[(r->n - k) % Q1_REPEAT_N] == s) {
			back = (int)k;
			break;
		}
	}
	r->sig[r->n % Q1_REPEAT_N] = s;
	r->n++;
	return back;
}

#endif
