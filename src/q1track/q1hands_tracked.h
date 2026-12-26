// q1hands_tracked.h: does Meta's hand tracking have this hand? (q1handsd.c; test_q1hands_tracked.c)
//
// A hand that it has not, status 4, comes with a place all the same: always the same one, some 20 cm behind the head, and a confidence of -1 for each
// finger, or of -0.0. "-0.0 >= 0" is true, so until 2026-12-27 such a sample was a tracked hand: 21 times in three minutes (worn), as the
// controllers and the hands took over from each other. The hand and its laser were drawn from there, through the eyes: half of the view went blue.
#pragma once

#include <stdint.h>

#define Q1HANDS_STATUS_LOST 4

static inline int q1hands_tracked(uint32_t status, const float confidence[5], const float rot[4])
{
	int any = 0;
	for (int i = 0; i < 5; i++)
		any |= confidence[i] >= 0.0f;
	const float n = rot[0] * rot[0] + rot[1] * rot[1] + rot[2] * rot[2] + rot[3] * rot[3];
	return status != Q1HANDS_STATUS_LOST && any && n > 0.9f && n < 1.1f;
}
