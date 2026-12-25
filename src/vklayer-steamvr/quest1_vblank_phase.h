// quest1_vblank_phase.h: where in the panels' period vrcompositor's vblanks are put, so that its frames are ready just before
// Monado takes one (2026-12-22, docs/performance.md).
//
// vrcompositor starts each frame a fixed time after the vblanks we give it, and a frame takes 1 to 9 ms to render (a game over
// Steam Link VR, whose picture Monado composites; the dashboard). With the vblanks on the panels' own vsync, a frame of
// ~3.5 ms was ready right as Monado took the one before: every frame waited a whole period more. So the vblanks follow the
// frames: each one ready less than Q1_PHASE_MARGIN_NS before Monado's tick (or after it) moves them earlier, each one ready
// sooner moves them a little later. Much less: a few frames in a hundred are left inside the margin, whatever the
// load and its jitter, and none past the tick.
//
// Which frames came after their tick is counted, not guessed (2026-12-24). One ready more than half a period before a tick was taken for
// one that had missed the tick before. At 104 Hz that is wrong for one in three: a frame that the GPU renders between two of Monado's
// warps is done 8 ms before its tick, one that a warp interrupts 2.5. Each was taken for a late one, the vblanks went earlier for ever,
// right round the period every ~64 frames, and each time round was a frame too many, one skipped, and the poses' times off by a period.
//
// No Vulkan in here: test_vblank_phase.c checks it on the PC.
#pragma once
#include <stdbool.h>
#include <stdint.h>

//! How long before Monado's tick a frame should be ready: the jitter of a frame's end (~1 ms at the dashboard), and what
//! Monado asks for before it lets go of a frame left waiting behind another (0.6 ms before the tick, quest1_frame_queue.h)
#define Q1_PHASE_MARGIN_NS 2500000
//! At most this much earlier a frame. vrcompositor's vblank thread sleeps 97 % of a period, then waits: a vblank that comes
//! more than 3 % (0.42 ms) sooner than the last is missed, and a frame with it
#define Q1_PHASE_EARLIER_NS 150000
//! A frame ready this much sooner than it has to be moves them later by a 32nd of it, and as little as Q1_PHASE_EARLIER_NS at most
#define Q1_PHASE_LATER_SHARE 32

//! A frame was ready at `ready`; Monado's ticks are at `tick` and every `per` before and after it. Returns the new offset of
//! the vblanks to the panels' vsync, (-per, 0], from the one they had. `shown`: the tick the frame before was ready for, 0 at first.
static inline int64_t q1_phase_frame(int64_t off, int64_t ready, int64_t tick, int64_t per, int64_t *shown)
{
	int64_t before = (tick - ready) % per; // the time left until the next tick
	if (before < 0)
		before += per;
	const int64_t ticks = (ready + before - *shown + per / 2) / per; // since the frame before
	*shown = ready + before;
	int64_t e = before - Q1_PHASE_MARGIN_NS;
	if (ticks == 2) // a tick went by without a frame: this one missed it
		e -= per;
	else if (ticks <= 0) // two for the same tick: this one could have waited for the next. (After a late frame the two cancel out; when it
		e += per;    // is every third that comes sooner, the vblanks move until they all have a tick each)
	if (e < 0)
		off -= -e < Q1_PHASE_EARLIER_NS ? -e : Q1_PHASE_EARLIER_NS;
	else
		off += e / Q1_PHASE_LATER_SHARE < Q1_PHASE_EARLIER_NS ? e / Q1_PHASE_LATER_SHARE : Q1_PHASE_EARLIER_NS;
	off %= per;
	return off > 0 ? off - per : off;
}

// Frames with nothing in them (2026-12-24). While a stream's pictures go to Monado by themselves (quest1_live.c) and no menu is open, vrcompositor drew 104
// empty frames a second, for most of a CPU core, next to the decoder's and vrlink's threads. After a second of them it gets every other vblank; the first frame
// that has something in it is one of these at the latest, and all vblanks come again from there.
#define Q1_REST_AFTER 100 //!< empty frames in a row

//! How many of the panels' periods from one vblank to the next: `empty` frames in a row had nothing in them
static inline int q1_vblank_every(unsigned empty) { return empty >= Q1_REST_AFTER ? 2 : 1; }

// Frames that the GPU has no time for (2026-12-25). Over a stream whose pictures go by themselves, vrcompositor's frames hold the panels' frames, the laser and
// the controllers; the pictures and Steam's page are Monado's, at the panels' rate. With the room view, the dashboard in use and a spectator the GPU
// is full, and vrcompositor, which starts a frame at each vblank whatever became of the last ones, got 30 to 80 of them a second, uneven and
// up to 95 ms old, while the spectator (12 a second of its 28) and the cameras (5 of 25) went without. So it gets every other vblank, or every
// third, for as long as its frames are not rendered within the time they have: fewer, evenly, and what is left goes to the others.
#define Q1_LOAD_MOST 3
#define Q1_LOAD_HOLD_NS 2000000000ull      //!< at least so long at a slower rate, and twice as long each time the faster one
#define Q1_LOAD_HOLD_MOST_NS 32000000000ull //!< did not last

struct q1_load
{
	int every;            //!< periods from one vblank to the next; 0: not begun
	double took;          //!< from a frame's present to its rendering's end, averaged over ~16 frames, ns
	uint64_t since_ns;    //!< the last change
	uint64_t hold_ns;
};

//! A frame was rendered `took` after its present. Returns the periods from one vblank to the next from here on.
static inline int q1_load_frame(struct q1_load *l, int64_t took, int64_t per, uint64_t now)
{
	if (!l->every)
		*l = (struct q1_load){.every = 1, .since_ns = now, .hold_ns = Q1_LOAD_HOLD_NS};
	l->took += ((double)took - l->took) / 16;
	if (l->took > (double)per * l->every && l->every < Q1_LOAD_MOST) {
		const bool again = now - l->since_ns < 2 * Q1_LOAD_HOLD_NS;
		l->hold_ns = !again ? Q1_LOAD_HOLD_NS : l->hold_ns < Q1_LOAD_HOLD_MOST_NS ? 2 * l->hold_ns : l->hold_ns;
		l->every++;
		l->since_ns = now;
	} else if (l->every > 1 && ((l->took < (double)per * 0.6 && now - l->since_ns > l->hold_ns) ||
	                            // (nothing to do any more: the menu was closed)
	                            (l->took < (double)per * 0.2 && now - l->since_ns > Q1_LOAD_HOLD_NS / 4))) {
		l->every--;
		l->since_ns = now;
	}
	return l->every;
}

//! The vblank after the one at `last`: on the grid of `base` and `per`, `every` periods on, at the nearest
static inline int64_t q1_vblank_next(int64_t base, int64_t per, int64_t last, int every)
{
	const int64_t from = last + per * (2 * every - 1) / 2;
	return base + (from > base ? (from - base + per - 1) / per : 0) * per;
}

//! vrcompositor's vblank thread comes to wait for a vblank `late` after its tick: is it answered at once? It sleeps 97 % of a period from
//! one to the next, so 0.29 ms are left at 104 Hz: a tick that Q1_PHASE_EARLIER_NS moved, or a CPU that was busy, and the tick is first.
//! Told of it at once, its next sleep ends in time again. Until 2026-12-24 such a wait went to the fence itself, whose empty submission
//! comes after the frame being rendered: 5 to 8 ms more, and the frame that vrcompositor starts from there was one lost (1.2 a second with
//! the dashboard over a stream at 104 Hz). Later than half a period it is nearer to the next tick, and waits for that one.
static inline bool q1_tick_at_once(int64_t late, int64_t per) { return late * 2 < per; }
