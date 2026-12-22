// quest1_late_decode.h: one late picture does not make all of those after it later (2026-12-22, docs/streaming.md "A picture
// that comes late made the next ones late too").
//
// The PC chooses when each picture will be shown, and vrlink shows it then. When vrlink says that a picture's decoding ended
// later than the PC had allowed for (message 04 0f, +8), the PC adds all of it at once to what it allows, and takes 2.7 ms a
// second back. A radio pause of 30 to 50 ms every few seconds, a big picture, a slow encoding: with one every 4 s the
// pictures were shown up to 22 ms later than they could, all the time, for the sake of the two or three that were late, and
// that were shown late anyway.
//
// So a decoding is said to have ended no later, after the time the PC gave the picture, than 99 % of those of the last 8 s
// did. A lasting change (heavier pictures, a slower link) is past that 1 % within 6 pictures, and then said as it is.
// 99 %, 8 s: on the PC's log of a worn session (4099 pictures, simulated), 81 ms from the game's start to the light instead of
// 95, with 42 pictures a minute that miss their moment instead of 17; 98 %: 77 ms and 59; the median and 3 ms: 68 ms, 268.
//
// No vrlink in here: test_late_decode.c.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define Q1_LATE_N 576 // pictures, 8 s
#define Q1_LATE_MIN 144 // nothing is held back before this many
#define Q1_LATE_OVER 100 // one in this many may be later than what is said
#define Q1_LATE_JUMP_US 200000 // further from the usual than this: another session, or the PC's clock changed

struct q1_late
{
	int32_t ring[Q1_LATE_N], sorted[Q1_LATE_N]; // the same values, by age and by size
	int n, at;
};

//! The first of the sorted values that is not under v
static inline int q1_late_find(const struct q1_late *s, int32_t v)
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
static inline int32_t q1_late_said(struct q1_late *s, int32_t took)
{
	int32_t said = took;
	if (s->n) {
		int64_t off = (int64_t)took - s->sorted[s->n / 2];
		if (off > Q1_LATE_JUMP_US || off < -Q1_LATE_JUMP_US)
			s->n = s->at = 0;
	}
	if (s->n >= Q1_LATE_MIN) {
		int32_t most = s->sorted[s->n - 1 - s->n / Q1_LATE_OVER];
		if (took > most)
			said = most;
	}
	if (s->n == Q1_LATE_N) { // the oldest goes
		int i = q1_late_find(s, s->ring[s->at]);
		memmove(s->sorted + i, s->sorted + i + 1, (size_t)(--s->n - i) * sizeof(*s->sorted));
	}
	int i = q1_late_find(s, took);
	memmove(s->sorted + i + 1, s->sorted + i, (size_t)(s->n++ - i) * sizeof(*s->sorted));
	s->sorted[i] = took;
	s->ring[s->at] = took;
	s->at = (s->at + 1) % Q1_LATE_N;
	return said;
}
