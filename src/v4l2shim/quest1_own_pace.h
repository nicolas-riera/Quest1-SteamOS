// quest1_own_pace.h: vrlink at the panels' pace while its pictures go to Monado by themselves (2026-12-24, src/vklayer-steamvr/quest1_live.c).
//
// vrlink's frame is WaitGetPoses, a look at the time, a picture taken and submitted. WaitGetPoses returns with vrcompositor's frames: under a heavy
// dashboard, 70 times a second at 104 Hz, and vrlink left the pictures between two of them out. While the layer takes them by itself, vrlink's
// WaitGetPoses returns at each of Monado's ticks. The real one goes on in a thread of its own, for vrcompositor, which must see an app that lives:
// one submit reaches it for each that returned there, the others end at the layer.
//
// Here: when a frame begins, when its picture is taken, and which submits go on. No vrlink in it: test_own_pace.c.
#pragma once
#include <stdbool.h>
#include <stdint.h>

//! When the frame after the one that began at `last` (0: none) begins: Monado's next tick, `lead` before a vsync (`vsync` is one of them), one a
//! period; one just missed is not waited for again.
static inline int64_t q1_pace_next(int64_t now, int64_t last, int64_t vsync, int64_t period, int64_t lead)
{
	int64_t t = vsync - lead;
	t += (now - t) / period * period;
	while (t > now) // (a vsync that is to come)
		t -= period;
	// t is the last tick there was: this frame's, when the last frame was an earlier one's
	if (last && t - last < period / 2)
		t += period;
	return t;
}

// When its picture is taken, in the frame. The copy runs on the GPU ring of Monado's warp. Monado knows of the picture as the copy is submitted, and its warp
// waits for the copy on the GPU. So the copy is to end about when the warp, whose vertices take the CPU 0.9 ms after the tick, wants to begin:
// sooner, and the picture is older than it has to be, later, and the warp is late. How long it takes by itself is measured (q1_poses::made_us): 3 ms.
#define Q1_PACE_N 128          //!< pictures looked back on
#define Q1_PACE_AFTER_US 1500  //!< from the tick to the submit at least: the warp is on its way by then
#define Q1_PACE_ROOM_US (-600)  //!< from the copy's end to the tick, for all but the three slowest: after it
#define Q1_PACE_LEAST_US 1500  //!< from the submit to the tick at least: Monado has to know of it by then

struct q1_keep
{
	uint16_t made[Q1_PACE_N];
	uint32_t n;
	int32_t keep_us; //!< from the submit to the tick
};

//! The last picture was at Monado made_us after its submit. How long before the next tick to submit, for a period of period_us.
static inline int32_t q1_keep_made(struct q1_keep *k, uint32_t made_us, int32_t period_us)
{
	const int32_t most = period_us - Q1_PACE_AFTER_US;
	if (!k->n)
		k->keep_us = most;
	k->made[k->n++ % Q1_PACE_N] = (uint16_t)(made_us > 60000 ? 60000 : made_us);
	const uint32_t n = k->n < Q1_PACE_N ? k->n : Q1_PACE_N;
	uint32_t slow[4] = {0}; // the four slowest, the slowest first
	for (uint32_t i = 0; i < n; i++) {
		uint32_t v = k->made[i];
		for (int j = 0; j < 4; j++)
			if (v > slow[j]) {
				const uint32_t w = slow[j];
				slow[j] = v, v = w;
			}
	}
	const int32_t by_copy = (int32_t)slow[3] + Q1_PACE_ROOM_US, want = by_copy > Q1_PACE_LEAST_US ? by_copy : Q1_PACE_LEAST_US;
	// sooner at once by much, later by little: the PC follows it (quest1_late_start.h)
	k->keep_us += want > k->keep_us ? (want - k->keep_us > 200 ? 200 : want - k->keep_us) : (k->keep_us - want > 10 ? -10 : want - k->keep_us);
	if (k->keep_us > most)
		k->keep_us = most;
	return k->keep_us;
}

//! What SteamVR says of the frame being made (IVRClientInternal_XXX slot 60, 2.19.3), ns of its clock
struct q1_seen
{
	int64_t now, vsync, period, seen; //!< now; the last vsync; the display's period; when the frame will be seen
};

//! The same for a picture that a tick at `tick` takes, `lead` before the vsync that shows it. SteamVR counts from vrcompositor's own frames: behind a heavy
//! dashboard its answer jumped by a period or two from one of vrlink's frames to the next, and the PC predicts the head for that moment. What it
//! adds from a vsync to the light stays its own. `now`, `tick`, `vsync`: CLOCK_MONOTONIC. False: not as known, left alone.
static inline bool q1_seen_own(struct q1_seen *s, int64_t now, int64_t tick, int64_t vsync, int64_t period, int64_t lead)
{
	const int64_t in = s->seen - s->vsync;
	if (s->period < 5000000 || s->period > 40000000 || in < 0 || in > 200000000 || tick + lead < now || tick + lead - now > 60000000)
		return false;
	const int64_t light = in % s->period; // (from a vsync to the light)
	int64_t last = vsync + (now - vsync) / period * period;
	if (last > now)
		last -= period;
	s->vsync = s->now + (last - now);
	s->period = period;
	// (a hair under a whole period is none)
	s->seen = s->now + (tick + lead - now) + (light > period - 500000 ? 0 : light);
	return true;
}

//! vrcompositor's side: its WaitGetPoses returned and its submit has not come yet, or it is being waited for
enum q1_turn
{
	Q1_TURN_NONE, //!< the submit was made: its next WaitGetPoses has to be called
	Q1_TURN_WAIT, //!< ... and is
	Q1_TURN_OPEN, //!< it returned: a submit goes on to vrcompositor
};
