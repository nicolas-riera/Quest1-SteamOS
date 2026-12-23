/* Whether Meta's tracking follows when the hands are asked for (q1handsd.c). Plain C, tested by test_q1hands_asked.c.
 *
 * The hands are asked for through a preference of Meta's (hand_tracking_enabled), and trackingservice takes it up in 0.6 s.
 * 2026-12-23, the first start of a new installation: asked for five times in four minutes, never taken up, while the head and
 * the controller worked; every start after it was fine, and seven replays of a first start too. The change did not reach
 * trackingservice. Nothing looked, so the hands stayed away until the next start. The store also refuses the key ("has wrong
 * type") for up to 2.6 s after it starts, and that answer was not looked at either.
 *
 * So the hands asked for and not there: asked again every 1.5 s, and after three times the tracking stack is started again
 * (5.6 s without tracking), twice in a boot at most. */
#pragma once

#include <stdint.h>

#define Q1HANDS_ASK_AGAIN_NS 1500000000LL
#define Q1HANDS_ASKS 3
#define Q1HANDS_REPAIRS 2

enum q1hands_asked_do { Q1HANDS_FINE, Q1HANDS_ASK_AGAIN, Q1HANDS_REPAIR };

struct q1hands_asked {
	int64_t since; /* asked for and not there since then, or since the last time it was asked again; 0: fine */
	int asks;
	int repairs; /* in this boot: the caller keeps it over its own restart */
};

/* The hands given up while they were being asked for again: that is two programs one after the other in the background, off
 * then on, and the "off" of who takes a controller in between can end before their "on". Meta's tracking then keeps to the
 * hands and leaves the controllers alone. So off and still there after 1.5 s: true, off is to be said again. */
static inline int q1hands_left_on(int64_t *since, int64_t now, int off, int there)
{
	if (!off || !there) {
		*since = 0;
		return 0;
	}
	if (!*since)
		*since = now;
	if (now - *since < Q1HANDS_ASK_AGAIN_NS)
		return 0;
	*since = now;
	return 1;
}

/* At each update. `there`: libossdk says hands; `tracked`: the head is tracked, without that nothing can be told. */
static inline enum q1hands_asked_do q1hands_asked_step(struct q1hands_asked *a, int64_t now, int asked, int there, int tracked)
{
	if (!asked || there || !tracked) {
		a->since = 0;
		a->asks = 0;
		return Q1HANDS_FINE;
	}
	if (!a->since)
		a->since = now;
	if (now - a->since < Q1HANDS_ASK_AGAIN_NS)
		return Q1HANDS_FINE;
	a->since = now;
	if (a->asks < Q1HANDS_ASKS) {
		a->asks++;
		return Q1HANDS_ASK_AGAIN;
	}
	a->asks = 0;
	if (a->repairs >= Q1HANDS_REPAIRS)
		return Q1HANDS_ASK_AGAIN;
	a->repairs++;
	return Q1HANDS_REPAIR;
}
