// quest1_blackhold.h: whether a picture of the stream is one of the PC's black ones, to be left out (the last picture stays).
//
// The PC's compositor sometimes overwrites its target before vrlink's host took it ("WaitForAcquire timed out; rendering
// the next frame before the driver took the sync texture"): black pictures, cut in and out with no fade, 717 runs of 1006
// of 1 to 4 pictures in a worn session of 65 min (2026-12-03). The rule then grew: up to 72 pictures held, as soon as 40 %
// of the samples were newly black next to the last picture with light in half of it. 2026-12-22, worn, Beat Saber: "many
// micro freezes, unplayable". Its lights flash, then the scene is dark again: 238 runs held in 9 minutes, 210 pictures of
// the 24 s of a song (up to 49 in a row), for one line of the PC's about its target. No counter showed it: a picture held
// is re-projected like any other.
//
// So only a picture that is black all over, right after one that was not, and Q1_BLACK_HOLD pictures at most (56 ms): a
// game's dark scene keeps something lit (its notes, its sabers, a menu), and one that cuts to black is not kept waiting.
//
// No Vulkan in here: test_blackhold.c checks it on the PC (tests/test_native.py). The caller holds its own lock.
#ifndef QUEST1_BLACKHOLD_H
#define QUEST1_BLACKHOLD_H

#include <stdbool.h>
#include <stdint.h>

#define Q1_BLACK_N 512    //!< samples of a picture's luma
#define Q1_BLACK_LUMA 18  //!< the decoder's black (video range: 16), not a dark scene's 17-28 with its noise
#define Q1_BLACK_ALL 502  //!< samples at black of a black picture: 98 %
#define Q1_BLACK_LIT 410  //!< at most this many of them in the picture before: 80 %, else nobody would see the black
#define Q1_BLACK_HOLD 4
#define Q1_BLACK_AGE_NS 1200000000ull //!< an older picture is not shown again

struct q1_blackhold
{
	uint64_t lit_ns; //!< when the last picture with something in it came, 0: the last one shown was black or nearly
	unsigned run;    //!< black pictures in a row
	unsigned held, runs, went_on; //!< for the log: pictures left out, their runs, runs that were longer
};

//! A new picture's samples, at now_ns: true to leave it out.
static inline bool q1_blackhold(struct q1_blackhold *b, const uint8_t luma[Q1_BLACK_N], uint64_t now_ns)
{
	unsigned black = 0;
	for (unsigned i = 0; i < Q1_BLACK_N; i++)
		black += luma[i] <= Q1_BLACK_LUMA;
	if (black < Q1_BLACK_ALL) {
		b->run = 0;
		b->lit_ns = black <= Q1_BLACK_LIT ? now_ns : 0;
		return false;
	}
	if (!b->lit_ns)
		return false;
	if (b->run == Q1_BLACK_HOLD || now_ns - b->lit_ns > Q1_BLACK_AGE_NS) {
		b->went_on += b->run > 0;
		b->lit_ns = 0; // the PC's own black: shown until there is a picture again
		return false;
	}
	b->runs += b->run++ == 0;
	b->held++;
	return true;
}

#endif
