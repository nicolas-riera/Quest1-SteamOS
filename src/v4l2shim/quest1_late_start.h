// quest1_late_start.h: how long vrlink waits before it takes a picture, so that it takes a newer one (issue #45, 2026-12-23,
// docs/streaming.md "vrlink took its pictures a period too early").
//
// SteamVR starts an app's frame long before it needs the app's picture: a game has to render in between. vrlink renders nothing:
// it took a picture and submitted it at once, and vrcompositor copied it 14.8 ms later, steady to half a millisecond (Steam Link
// VR in a real stream, SteamVR 2.19.3). So vrlink takes it later, by as much as leaves Q1_START_KEEP_US between its submit and the
// copy. Every picture is then shown that much sooner after it was made, with the same room for the late ones: the PC, told when
// the picture was really taken, starts the next ones that much later (quest1_decode_said.h).
//
// vrcompositor's layer says how long after its submit each picture was copied (quest1_views.h, q1_poses). The wait follows the
// shortest of the last seconds but two (one alone, 1 to 3 ms, comes every few minutes with vrcompositor late on its own), and moves by
// Q1_START_STEP_US a picture at most: the PC follows it at that pace. No layer that says it: no wait.
//
// No vrlink in here: test_late_start.c.
#pragma once
#include <stdint.h>

#define Q1_START_KEEP_US 5500
#define Q1_START_MOST_US 10000
#define Q1_START_STEP_US 30 // 2.2 ms a second
#define Q1_START_N 288 // pictures, 4 s

struct q1_start
{
	uint32_t copy[Q1_START_N]; // from the start of vrlink's frame, before its wait, to vrcompositor's copy: the wait changes nothing in it
	unsigned n;      // copies heard of
	int32_t wait_us; // now
};

//! The last picture, which had waited wait_us, was copied age_us after its submit. Returns the wait for the next one.
static inline int32_t q1_start_copied(struct q1_start *s, uint32_t age_us)
{
	s->copy[s->n++ % Q1_START_N] = (age_us > 30000 ? 30000 : age_us) + (uint32_t)s->wait_us;
	if (s->n < Q1_START_N)
		return s->wait_us;
	uint32_t a = UINT32_MAX, b = UINT32_MAX, c = UINT32_MAX; // the three shortest
	for (unsigned i = 0; i < Q1_START_N; i++) {
		const uint32_t v = s->copy[i];
		if (v < a)
			c = b, b = a, a = v;
		else if (v < b)
			c = b, b = v;
		else if (v < c)
			c = v;
	}
	const int32_t more = (int32_t)c - Q1_START_KEEP_US - s->wait_us;
	s->wait_us += more > Q1_START_STEP_US ? Q1_START_STEP_US : more < -Q1_START_STEP_US ? -Q1_START_STEP_US : more;
	if (s->wait_us < 0)
		s->wait_us = 0;
	if (s->wait_us > Q1_START_MOST_US)
		s->wait_us = Q1_START_MOST_US;
	return s->wait_us;
}
