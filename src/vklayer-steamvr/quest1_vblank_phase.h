// quest1_vblank_phase.h: where in the panels' period vrcompositor's vblanks are put, so that its frames are ready just before
// Monado takes one (2026-12-22, docs/performance.md).
//
// vrcompositor starts each frame a fixed time after the vblanks we give it, and a frame takes 1 to 9 ms to render (a game over
// Steam Link VR, whose picture Monado composites; the dashboard). With the vblanks on the panels' own vsync, a frame of
// ~3.5 ms was ready right as Monado took the one before: every frame waited a whole period more. So the vblanks follow the
// frames: each one ready less than Q1_PHASE_MARGIN_NS before Monado's tick (or after it) moves them earlier, each one ready
// sooner moves them a little later. Fifteen times less: about one frame in sixteen is left inside the margin, whatever the
// load and its jitter, and none past the tick.
//
// No Vulkan in here: test_vblank_phase.c checks it on the PC.
#pragma once
#include <stdint.h>

//! How long before Monado's tick a frame should be ready: the jitter of a frame's end (~1 ms at the dashboard), and what
//! Monado asks for before it lets go of a frame left waiting behind another (0.6 ms before the tick, quest1_frame_queue.h)
#define Q1_PHASE_MARGIN_NS 2500000
//! At most this much earlier a frame. vrcompositor's vblank thread sleeps 97 % of a period, then waits: a vblank that comes
//! more than 3 % (0.42 ms) sooner than the last is missed, and a frame with it
#define Q1_PHASE_EARLIER_NS 150000
//! At most this much later a frame
#define Q1_PHASE_LATER_NS 60000

//! A frame was ready at `ready`; Monado's ticks are at `tick` and every `per` before and after it. Returns the new offset of
//! the vblanks to the panels' vsync, (-per, 0], from the one they had.
static inline int64_t q1_phase_frame(int64_t off, int64_t ready, int64_t tick, int64_t per)
{
	int64_t before = (tick - ready) % per; // the time left until the next tick
	if (before < 0)
		before += per;
	int64_t e = before - Q1_PHASE_MARGIN_NS;
	if (e > per / 2) // just after a tick: it is the frame that is late, not one that is a whole period early
		e -= per;
	if (e < 0)
		off -= -e < Q1_PHASE_EARLIER_NS ? -e : Q1_PHASE_EARLIER_NS;
	else
		off += e / 32 < Q1_PHASE_LATER_NS ? e / 32 : Q1_PHASE_LATER_NS;
	off %= per;
	return off > 0 ? off - per : off;
}
