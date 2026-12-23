// quest1_decode_said.h: when the shim says that each picture's decoding ended, which sets how long the pictures of a Steam
// Link VR stream wait before they are shown (issue #45, 2026-12-23, docs/streaming.md "Every picture waited a period more").
//
// vrlink tells the PC when each decoding ended (message 04 0f, +8) and when it took the picture (+28). The PC (driver_vrlink
// 2.19.7, 0x1809f2a70, read there) chooses from these how long before its display a picture is started. Over its last 3 s it
// looks at the wait of each picture, from the end of its decoding to vrlink taking it, and keeps
//   - all of them but one in 200 at 2 ms or more, and
//   - the median at ONE WHOLE PERIOD or more, however steady the pictures come;
// it gives more time at once, and takes back 2.7 ms a second. So a picture waited 13.9 ms where 5 to 11 would do, and 5 ms
// more since 2026-12-22, when the shim said 5 ms too much (that night's measure could not tell a wait from a wait and a period).
//
// Two ways to say it, chosen by the stream itself:
//   - THE LONG WAIT, 18.9 ms, the way of 2026-12-22, for a stream whose pictures come unevenly: each decoding ended 5 ms later
//     than it did, and none later than the latest of a hundred over 8 s (one late picture made all of those after it later);
//   - THE SHORT WAIT, for a steady one: what the latest picture of the last minute needed, and Q1_SAID_SPARE_US. Each decoding
//     ended earlier than it did by the rest of the PC's period. A later picture than that takes one refresh to be shown, once:
//     the wait grows for it at once, for a minute. As soon as a picture of the last minute needed the long wait, it is that.
// So a stream that is not steady keeps the room it had. A minute, and no picture given up: the user stopped playing for the
// small freezes, not for the latency. (An earlier form gave up one in a hundred: 2 to 6 ms sooner, 1 to 10 more late a minute.)
//
// Another PC version may have another rule: if the pictures wait less than intended, the long way it is until the stream ends.
//
// No vrlink in here: test_decode_said.c, with the PC's rule.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define Q1_SAID_PERIOD_US 13924 // the panels' 71.82 Hz, which vrlink gives the PC
#define Q1_SAID_LATER_US 5000 // the long way: said to have ended this much later than it did
#define Q1_SAID_LONG_US (Q1_SAID_PERIOD_US + Q1_SAID_LATER_US)
#define Q1_SAID_SPARE_US 1500 // the short way: more than the latest of the last minute
#define Q1_SAID_SHORTEST_US 4000
#define Q1_SAID_SECOND 72
#define Q1_SAID_SECONDS 60 // how long a late picture counts
#define Q1_SAID_FIRST_S 20 // the long way at first
#define Q1_SAID_N 576   // pictures, 8 s
#define Q1_SAID_MIN 144 // nothing is held back before this many
#define Q1_SAID_OVER 100 // the long way: one in this many may be later than what is said
#define Q1_SAID_JUMP_US 200000 // further from the usual than this: a long pause, another session, or the PC's clock changed
#define Q1_SAID_PC_LEAST_US 2000 // what the PC wants the late ones to wait
//! A decoding that ended longer ago than this, or not yet, is not one: the message is not the one we know
#define Q1_SAID_AGE_US 200000u

struct q1_said
{
	int32_t ring[Q1_SAID_N], sorted[Q1_SAID_N]; // how long pictures took: the same values, by age and by size
	int n, at;
	int32_t last;                  // what the last picture took
	int32_t most[Q1_SAID_SECONDS]; // the latest of each of the last seconds, over the usual
	uint32_t count;                // pictures so far
	int32_t wait;                  // the wait intended for the usual picture: Q1_SAID_LONG_US, the long way
	int more;                      // pictures still to be said late, for the PC to give more time at once
	int waits, under;              // pictures timed, and those that waited less than intended
	bool other;                    // this PC does not keep to the rule: the long way
};

//! Whether `end` can be the end of a decoding, in a message sent at `now` (vrlink's clock, microseconds, both wrap)
static inline bool q1_said_is_end(uint32_t end, uint32_t now)
{
	return end && now - end <= Q1_SAID_AGE_US;
}

//! The first of the sorted values that is not under v
static inline int q1_said_find(const struct q1_said *s, int32_t v)
{
	int a = 0, b = s->n;
	while (a < b) {
		int m = (a + b) / 2;
		if (s->sorted[m] < v)
			a = m + 1;
		else
			b = m;
	}
	return a;
}

static inline void q1_said_add(struct q1_said *s, int32_t took)
{
	if (s->n == Q1_SAID_N) { // the oldest goes
		int i = q1_said_find(s, s->ring[s->at]);
		memmove(s->sorted + i, s->sorted + i + 1, (size_t)(--s->n - i) * sizeof(*s->sorted));
	}
	int i = q1_said_find(s, took);
	memmove(s->sorted + i + 1, s->sorted + i, (size_t)(s->n++ - i) * sizeof(*s->sorted));
	s->sorted[i] = took;
	s->ring[s->at] = took;
	s->at = (s->at + 1) % Q1_SAID_N;
}

//! `took`: from the PC's time of a picture to the end of its decoding, in microseconds, whatever the two clocks' distance.
//! Called once a picture. Returns what to say it took.
static inline int32_t q1_said_took(struct q1_said *s, int32_t took)
{
	const int32_t last = s->last;
	s->last = took;
	if (s->n) {
		const int64_t off = (int64_t)took - s->sorted[s->n / 2];
		if (off > Q1_SAID_JUMP_US || off < -Q1_SAID_JUMP_US) {
			const bool other = s->other;
			memset(s, 0, sizeof(*s));
			s->last = took, s->other = other;
		}
	}
	const uint32_t second = s->count++ / Q1_SAID_SECOND;
	if (s->count % Q1_SAID_SECOND == 1)
		s->most[second % Q1_SAID_SECONDS] = 0;
	if (s->n < Q1_SAID_MIN) {
		q1_said_add(s, took);
		s->wait = Q1_SAID_LONG_US;
		return took + Q1_SAID_LATER_US;
	}
	const int32_t usual = s->sorted[s->n / 2], late = s->sorted[s->n - 1 - s->n / Q1_SAID_OVER], off = took - usual;
	// late only because it waited behind a later one, by about a period less: the same pause, counted once
	const bool behind = took > late && (int64_t)last - took > Q1_SAID_PERIOD_US / 2;
	if (!behind)
		q1_said_add(s, took);
	// one that even the long way misses says nothing of the short one
	const int32_t reach = late - usual + Q1_SAID_PC_LEAST_US + Q1_SAID_LATER_US;
	if (off > s->most[second % Q1_SAID_SECONDS] && off <= (reach > Q1_SAID_LONG_US ? reach : Q1_SAID_LONG_US))
		s->most[second % Q1_SAID_SECONDS] = off;
	int32_t need = 0;
	for (int i = 0; i < Q1_SAID_SECONDS; i++)
		need = s->most[i] > need ? s->most[i] : need;
	need += Q1_SAID_SPARE_US;
	if (need < Q1_SAID_SHORTEST_US)
		need = Q1_SAID_SHORTEST_US;
	if (s->other || need >= Q1_SAID_LONG_US || s->count <= Q1_SAID_FIRST_S * Q1_SAID_SECOND) {
		s->wait = Q1_SAID_LONG_US;
		return (took < late ? took : late) + Q1_SAID_LATER_US;
	}
	if (need > s->wait + 500)
		s->more = 2; // the PC takes the second latest of its 3 s
	s->wait = need;
	if (s->more) {
		s->more--;
		return usual + need - Q1_SAID_PC_LEAST_US;
	}
	const int32_t top = Q1_SAID_PERIOD_US - Q1_SAID_PC_LEAST_US - 500; // later than this moves the PC
	return usual + (off < top ? off : top) - (Q1_SAID_PERIOD_US - need);
}

//! How long a picture really waited, from the end of its decoding to vrlink taking it. Called once a picture. In 4 s of the
//! short way, the PC's rule lets no more than a few of the usual ones wait less than intended.
static inline void q1_said_waited(struct q1_said *s, int32_t wait)
{
	if (s->wait >= Q1_SAID_LONG_US) {
		s->waits = s->under = 0;
		return;
	}
	s->under += wait < s->wait - 1500;
	if (++s->waits < 2 * Q1_SAID_MIN)
		return;
	if (s->under > Q1_SAID_MIN + Q1_SAID_MIN / 2)
		s->other = true;
	s->waits = s->under = 0;
}
