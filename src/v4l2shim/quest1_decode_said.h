// quest1_decode_said.h: when the shim says that each picture's decoding ended, which sets how long the pictures of a Steam
// Link VR stream wait before they are shown (issue #45, 2026-12-23, docs/streaming.md "Every picture waited a period more").
//
// vrlink tells the PC when each decoding ended (message 04 0f, +8) and when it took the picture (+28). The PC (driver_vrlink
// 2.19.7, 0x1809f2a70, read there) chooses from these how long before its display a picture is started. Over its last 3 s it
// looks at the wait of each picture, from the end of its decoding to vrlink taking it, and keeps
//   - all of them but one in 200 at 2 ms or more, and
//   - the median at ONE WHOLE PERIOD or more, however steady the pictures come;
// it gives more time at once, and takes back 2.7 ms a second. So a picture waited 13.9 ms where 5 would do, and 5 ms more
// since 2026-12-22, when the shim said 5 ms too much (that night's measure could not tell a wait from a wait and a period).
//
// What the pictures need is the time of the late ones: the latest of a hundred over the last 8 s, and Q1_SAID_SPARE_US.
// So each decoding is said to have ended earlier than it did by the rest of the PC's period. When the pictures are so uneven
// that they need the whole period, nothing is taken off, or up to Q1_SAID_LATER_US added: never less room than before.
//
// And no decoding is said to have ended later than that latest of a hundred: one late picture (a radio pause, a slow
// encoding) made all of those after it later, for seconds (2026-12-22). A lasting change is past that 1 % within 6 pictures.
//
// Another PC version may have another rule: if the pictures wait less than intended for 2 s, less is taken off.
//
// No vrlink in here: test_decode_said.c, with the PC's rule.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define Q1_SAID_PERIOD_US 13924 // the panels' 71.82 Hz, which vrlink gives the PC
//! The room between the latest picture of a hundred and the moment vrlink takes it. On the PC's logs of three worn sessions,
//! simulated: 5 ms, 5, 13 and 16 more pictures a minute that miss their moment than before; 6.5, 1, 10 and 7; 8, 1, 6 and 6
#define Q1_SAID_SPARE_US 6500
#define Q1_SAID_LATER_US 5000
#define Q1_SAID_N 576   // pictures, 8 s
#define Q1_SAID_MIN 144 // as it is before this many
#define Q1_SAID_OVER 100 // one in this many may be later than what is said
#define Q1_SAID_FAR_US 200000 // further from the usual than this: a long pause, or the PC's clock changed...
#define Q1_SAID_FAR_N 36      // ...which this many in a row tell apart (half a second)
//! A decoding that ended longer ago than this, or not yet, is not one: the message is not the one we know
#define Q1_SAID_AGE_US 500000u

struct q1_said
{
	int32_t ring[Q1_SAID_N], sorted[Q1_SAID_N]; // how long pictures took: the same values, by age and by size
	int n, at, far_n;
	int32_t last; // what the last picture took
	int32_t wait[Q1_SAID_MIN]; // how long the last pictures waited
	int waits;
	int32_t back; // taken off less than intended by this much: this PC gives less than the period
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

//! What the latest picture of a hundred took
static inline int32_t q1_said_latest(const struct q1_said *s) { return s->sorted[s->n - 1 - s->n / Q1_SAID_OVER]; }

//! How long the usual picture has to wait for the late ones to be there in time
static inline int32_t q1_said_need(const struct q1_said *s)
{
	return q1_said_latest(s) - s->sorted[s->n / 2] + Q1_SAID_SPARE_US;
}

//! How much earlier than it did a decoding is said to have ended (under 0: later)
static inline int32_t q1_said_early(const struct q1_said *s)
{
	if (s->n < Q1_SAID_MIN)
		return 0;
	int32_t e = Q1_SAID_PERIOD_US - q1_said_need(s) - s->back;
	return e < -Q1_SAID_LATER_US ? -Q1_SAID_LATER_US : e;
}

//! `took`: from the PC's time of a picture to the end of its decoding, in microseconds, whatever the two clocks' distance.
//! Called once a picture. Returns what to say it took.
static inline int32_t q1_said_took(struct q1_said *s, int32_t took)
{
	const int32_t last = s->last;
	s->last = took;
	if (s->n) {
		int64_t off = (int64_t)took - s->sorted[s->n / 2];
		if (off > Q1_SAID_FAR_US || off < -Q1_SAID_FAR_US) {
			// one alone or a few: a pause. Told as it was, the PC would give its most, 7 periods, for the next 9 s
			if (s->n >= Q1_SAID_MIN && ++s->far_n < Q1_SAID_FAR_N)
				return q1_said_latest(s) - q1_said_early(s);
			memset(s, 0, sizeof(*s));
			s->last = took;
		} else {
			s->far_n = 0;
			// late because of the pause before it, by about a period less than the picture before: the same pause, once
			if (s->n >= Q1_SAID_MIN && took > q1_said_latest(s) && (int64_t)last - took > Q1_SAID_PERIOD_US / 2)
				return q1_said_latest(s) - q1_said_early(s);
		}
	}
	int32_t said = took;
	if (s->n >= Q1_SAID_MIN && said > q1_said_latest(s))
		said = q1_said_latest(s);
	said -= q1_said_early(s);
	if (s->n == Q1_SAID_N) { // the oldest goes
		int i = q1_said_find(s, s->ring[s->at]);
		memmove(s->sorted + i, s->sorted + i + 1, (size_t)(--s->n - i) * sizeof(*s->sorted));
	}
	int i = q1_said_find(s, took);
	memmove(s->sorted + i + 1, s->sorted + i, (size_t)(s->n++ - i) * sizeof(*s->sorted));
	s->sorted[i] = took;
	s->ring[s->at] = took;
	s->at = (s->at + 1) % Q1_SAID_N;
	return said;
}

//! How long a picture really waited, from the end of its decoding to vrlink taking it. Called once a picture. When the usual
//! wait of 2 s is 1.5 ms or more under what is needed, the PC does not keep to the rule above: less is taken off from then on.
static inline void q1_said_waited(struct q1_said *s, int32_t wait)
{
	s->wait[s->waits++] = wait;
	if (s->waits < Q1_SAID_MIN)
		return;
	s->waits = 0;
	if (s->n < Q1_SAID_N)
		return;
	int below = 0, above = 0;
	const int32_t need = q1_said_need(s), top = Q1_SAID_PERIOD_US + Q1_SAID_LATER_US;
	const int32_t want = need < top ? need : top;
	for (int i = 0; i < Q1_SAID_MIN; i++)
		below += s->wait[i] < want - 1500, above += s->wait[i] > want + 1500;
	if (below > Q1_SAID_MIN / 2)
		s->back += 1500;
	else if (above > Q1_SAID_MIN / 2 && s->back)
		s->back -= 500;
	if (s->back > top)
		s->back = top;
}
