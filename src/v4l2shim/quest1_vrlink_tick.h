// vrlink 2.19.3's retransmission timer reads the time a little ahead, so that it never sees a packet received after
// its own clock read (issue #8, docs/streaming.md "vrlink's timer read the time before the packet it compared").
//
// Its EventsThread looks at the frame being received every few milliseconds (0x57b94 in 0x578b0): it reads the time
// (0x3c850: CLOCK_MONOTONIC_RAW in microseconds, 32 bits), then the time of the frame's last packet, which the receive
// thread (RXT<address>) writes as each packet comes in (0x57f98), and goes on only when now - last > 3999 us, in
// unsigned 32 bits. When the receive thread stores a packet between the timer's two reads, the last packet is newer
// than "now": the difference wraps to ~4.29e9, the timer goes on as if the frame had stalled for an hour, counts every
// packet not received yet as missing ((now - first - 4000) / 104 us per packet, wrapped too), and a frame of more than
// 511 packets ends the stream: "too many packets were missing even to retransmit. Aborting stream." (~220 ms without a
// picture, one every ~3-6 minutes in a heavy VRChat world). Caught in the act on 2026-12-18: the aborting thread was
// EventsThread, and the frame's last packet was 134 us newer than the timer's "now" (71 of 652 packets in, the last
// one less than 1 us before). Raising EventsThread to the receive thread's priority did not help (3 aborts in 23
// minutes against 3 in 19): the timer is also delayed by interrupts and by Monado and the tracking above both.
//
// So the timer's own clock read (and only that one: the helper has 91 callers) returns the time 1 ms ahead. A packet
// stored in the 1 ms after the read can no longer be newer than the timer's "now". The price: the timer asks for
// packets after 3 ms of silence instead of 4, and counts ~10 more packets of the frame as due.
#ifndef QUEST1_VRLINK_TICK_H
#define QUEST1_VRLINK_TICK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#define Q1_TICK_AHEAD_NS 1000000L

// The time helper's call into clock_gettime returns to helper_ret; the helper's frame record (x29 inside it: the
// caller's x29, then its return address) says who called it. Both addresses 0: not the vrlink build they come from.
static inline bool q1_tick_is_timer(uintptr_t ret, const uintptr_t *helper_frame, uintptr_t helper_ret,
                                    uintptr_t timer_ret)
{
	return helper_ret && timer_ret && ret == helper_ret && helper_frame && helper_frame[1] == timer_ret;
}

// The bytes `want` at base + off, looked at only where one of the program's segments (offsets from base, end excluded)
// holds them all: another vrlink build may be laid out differently, and must be left alone, not crash (2026-12-22).
struct q1_seg {
	uintptr_t from, to;
};
static inline bool q1_code_is(uintptr_t base, const struct q1_seg *seg, int nseg, uintptr_t off, const void *want, size_t n)
{
	for (int i = 0; base && i < nseg; i++)
		if (off >= seg[i].from && off < seg[i].to && n <= seg[i].to - off)
			return !memcmp((const void *)(base + off), want, n);
	return false;
}

static inline void q1_tick_ahead(struct timespec *ts, long ns)
{
	ts->tv_nsec += ns;
	while (ts->tv_nsec >= 1000000000L) {
		ts->tv_nsec -= 1000000000L;
		ts->tv_sec++;
	}
}

#endif
