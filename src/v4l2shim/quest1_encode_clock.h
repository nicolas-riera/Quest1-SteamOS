// quest1_encode_clock.h: the time Steam sees an encode take, for its "Hardware encoding is too slow" rule.
//
// 2026-12-22 (user, filming with the spectator stream): the PC's picture turned plain green, three times. Steam
// (steamui.so) times each encode, copy and wait included, against 30 ms: a late one adds 5 to a counter, one in time takes
// 1 off, and at 500 it drops the hardware encoder for that stream ("V4L2: Hardware encoding is too slow, disabling"), then
// the next codec's, then goes on with x264. With the headset's CPU full, more than one encode in six is late (16 to 57 ms)
// and it is a matter of a minute or two. x264 took 150 to 330 ms a frame there, on that same CPU, and got Steam's own
// picture, which is empty here: Monado's frames go into venus's buffers (quest1_v4l2.c). So the hardware encoder is never
// the worse choice, and the rule must not fire.
//
// Steam reads its clock (libtier0's Plat_RelativeTicks) when the encode starts and right after the bitstream is dequeued.
// The library stands in front of that function: the one reading that follows an encoder's bitstream, on that thread, is
// at most 25 ms after the start. Every other reading is the real one, and a reading never goes below an earlier one of its
// thread. Should Steam stop reading its clock there, one later reading is a few ms early, nothing more.
#pragma once
#include <stdbool.h>
#include <stdint.h>

struct q1_encode_clock {
	uint64_t last;  // the thread's last reading, as returned
	uint64_t start; // the reading before the raw frame was queued: the encode's start
	bool queued;    // a raw frame was queued on this thread, its bitstream not dequeued yet
	bool armed;     // the bitstream came: the next reading closes the measure
};

static inline void q1_encode_queued(struct q1_encode_clock *c)
{
	c->start = c->last;
	c->queued = c->last != 0;
	c->armed = false;
}

static inline void q1_encode_done(struct q1_encode_clock *c)
{
	c->armed = c->queued;
	c->queued = false;
}

//! What a reading of now gives; hz: the clock's ticks a second.
static inline uint64_t q1_encode_read(struct q1_encode_clock *c, uint64_t now, uint64_t hz)
{
	if (c->armed) {
		uint64_t most = c->start + hz / 40;
		c->armed = false;
		if (hz && now > most)
			now = most > c->last ? most : c->last;
	}
	return c->last = now;
}
