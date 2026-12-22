// Unit test of quest1_vrlink_tick.h: only vrlink's timer read (the helper's return address and its caller's both
// matching) is moved ahead, by 1 ms with the nanoseconds carried; the race it closes (a packet stored between the
// timer's two reads) no longer wraps the timer's unsigned difference. Build: gcc -std=gnu11 -O2 test_vrlink_tick.c
#include "quest1_vrlink_tick.h"

#include <stdio.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

// vrlink's test, 0x57b98-0x57ba4: go on (look for missing packets) when (uint32)(now - last) > 3999
static bool timer_goes_on(uint32_t now_us, uint32_t last_us) { return (uint32_t)(now_us - last_us) > 0xf9f; }

static uint32_t us_of(const struct timespec *ts)
{
	return (uint32_t)((uint64_t)ts->tv_sec * 1000000u + (uint64_t)ts->tv_nsec / 1000u);
}

int main(void)
{
	const uintptr_t base = 0x5500000000, helper_ret = base + 0x3c864, timer_ret = base + 0x57b98;
	uintptr_t timer_frame[2] = {0x7f00001000, timer_ret}, other_frame[2] = {0x7f00001000, base + 0x60000};

	CHECK(q1_tick_is_timer(helper_ret, timer_frame, helper_ret, timer_ret));
	CHECK(!q1_tick_is_timer(helper_ret, other_frame, helper_ret, timer_ret)); // the helper's 90 other callers
	CHECK(!q1_tick_is_timer(base + 0x1234, timer_frame, helper_ret, timer_ret)); // any other clock_gettime
	CHECK(!q1_tick_is_timer(helper_ret, NULL, helper_ret, timer_ret));
	CHECK(!q1_tick_is_timer(0, timer_frame, 0, 0)); // another vrlink build: nothing matched
	CHECK(!q1_tick_is_timer(helper_ret, timer_frame, 0, timer_ret));

	// code is compared only inside a segment: nothing past its end is read, whatever another build looks like
	static const char prog[] = "....code....";
	const struct q1_seg seg[] = {{0, 2}, {4, 8}};
	const uintptr_t at = (uintptr_t)prog;
	CHECK(q1_code_is(at, seg, 2, 4, "code", 4));
	CHECK(!q1_code_is(at, seg, 2, 4, "core", 4));
	CHECK(!q1_code_is(at, seg, 2, 5, "ode.", 4)); // runs past the segment's end
	CHECK(!q1_code_is(at, seg, 2, 0x1c5348, "gLimitMBPS", 11));
	CHECK(!q1_code_is(at, seg, 2, 2, "..", 2)); // between two segments
	CHECK(!q1_code_is(0, seg, 2, 4, "code", 4));

	struct timespec ts = {.tv_sec = 10, .tv_nsec = 999500000L};
	q1_tick_ahead(&ts, Q1_TICK_AHEAD_NS);
	CHECK(ts.tv_sec == 11 && ts.tv_nsec == 500000L);
	ts = (struct timespec){.tv_sec = 3, .tv_nsec = 0};
	q1_tick_ahead(&ts, Q1_TICK_AHEAD_NS);
	CHECK(ts.tv_sec == 3 && ts.tv_nsec == 1000000L);

	// the race of 2026-12-18: the timer reads the time, the receive thread stores a packet 134 us later
	struct timespec timer_now = {.tv_sec = 5000, .tv_nsec = 123456000L};
	uint32_t last = us_of(&timer_now) + 134;
	CHECK(timer_goes_on(us_of(&timer_now), last)); // without the fix: a wrapped difference, the stream aborted
	q1_tick_ahead(&timer_now, Q1_TICK_AHEAD_NS);
	CHECK(!timer_goes_on(us_of(&timer_now), last)); // with it: the frame is still arriving, nothing asked
	// a frame really stalled still gets its packets asked for, after 3 ms of silence instead of 4
	struct timespec stalled = {.tv_sec = 5000, .tv_nsec = 123456000L};
	uint32_t old = us_of(&stalled) - 3100;
	CHECK(!timer_goes_on(us_of(&stalled), old));
	q1_tick_ahead(&stalled, Q1_TICK_AHEAD_NS);
	CHECK(timer_goes_on(us_of(&stalled), old));

	if (fails)
		return 1;
	printf("test_vrlink_tick: ok\n");
	return 0;
}
