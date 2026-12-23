// quest1_decode_said.h: when the shim says that each picture's decoding ended, which sets how long the pictures of a Steam
// Link VR stream wait before they are shown (issue #45, docs/streaming.md "Every picture waited a period more").
//
// vrlink tells the PC when each decoding ended (message 04 0f, +8) and when it took the picture (+28). The PC (driver_vrlink
// 2.19.7, 0x1809f2a70, read there) chooses from these how long before its display a picture is started. Over its last 3 s it
// looks at the wait of each picture, from the end of its decoding to vrlink taking it, and keeps
//   - all of them but one in 200 at 2 ms or more, and
//   - the median at ONE WHOLE PERIOD or more, however steady the pictures come;
// it gives more time at once, and takes back 2.7 ms a second.
//
// - Each decoding is said to have ended Q1_SAID_LATER_US later than it did, so the usual picture waits 18.9 ms. That is room for
//   the late ones: most come within 5 ms of the usual, a few a minute 10 to 20 ms late, in bursts. A shorter wait is a trade: each
//   millisecond less costs 0.3 to 0.5 more pictures a minute that miss their moment, whatever the rule (2026-12-23, recorded in
//   real streams; rules that go shorter while the stream is steady were tried, and are no better).
// - And none is said to have ended later, after the time the PC gave the picture, than the latest of a hundred over 8 s: with
//   one late picture every 4 s (a radio pause, a slow encoding) all of them were shown up to 22 ms later, for the sake of those that
//   were late anyway (2026-12-22). A lasting change is past that 1 % within 6 pictures, and then said as it is.
//
// No vrlink in here: test_decode_said.c, with the PC's rule.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define Q1_SAID_LATER_US 5000
#define Q1_SAID_N 576   // pictures, 8 s
#define Q1_SAID_MIN 144 // nothing is held back before this many
#define Q1_SAID_OVER 100 // one in this many may be later than what is said
#define Q1_SAID_JUMP_US 200000 // further from the usual than this: another session, or the PC's clock changed
//! A decoding that ended longer ago than this, or not yet, is not one: the message is not the one we know
#define Q1_SAID_AGE_US 200000u

struct q1_said
{
	int32_t ring[Q1_SAID_N], sorted[Q1_SAID_N]; // how long pictures took: the same values, by age and by size
	int n, at;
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

//! `took`: from the PC's time of a picture to the end of its decoding, in microseconds, whatever the two clocks' distance.
//! Called once a picture. Returns what to say it took.
static inline int32_t q1_said_took(struct q1_said *s, int32_t took)
{
	int32_t said = took;
	if (s->n) {
		const int64_t off = (int64_t)took - s->sorted[s->n / 2];
		if (off > Q1_SAID_JUMP_US || off < -Q1_SAID_JUMP_US)
			s->n = s->at = 0;
	}
	if (s->n >= Q1_SAID_MIN) {
		const int32_t late = s->sorted[s->n - 1 - s->n / Q1_SAID_OVER];
		if (took > late)
			said = late;
	}
	if (s->n == Q1_SAID_N) { // the oldest goes
		int i = q1_said_find(s, s->ring[s->at]);
		memmove(s->sorted + i, s->sorted + i + 1, (size_t)(--s->n - i) * sizeof(*s->sorted));
	}
	int i = q1_said_find(s, took);
	memmove(s->sorted + i + 1, s->sorted + i, (size_t)(s->n++ - i) * sizeof(*s->sorted));
	s->sorted[i] = took;
	s->ring[s->at] = took;
	s->at = (s->at + 1) % Q1_SAID_N;
	return said + Q1_SAID_LATER_US;
}
