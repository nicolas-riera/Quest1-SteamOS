// q1_stick.h: which of two places keeps a controller's last stick position (q1trackd.c, get_ctrl). Plain C, tested by
// test_q1_stick.c. Until 2026-12-21 the first place stayed with the first controller ever seen: once another was paired
// in its stead, both controllers shared the second one, and a reading missing for one gave it the other's stick.
#pragma once
#include <stdint.h>

struct q1_stick
{
	uint64_t id; /* the controller's, 0: free */
	float x, y;
	int64_t t; /* of the last reading */
};

/* The place of controller `id`: its own, else a free one, else the one unused for the longest, emptied. */
static inline struct q1_stick *q1_stick_of(struct q1_stick s[2], uint64_t id)
{
	for (int i = 0; i < 2; i++)
		if (s[i].id == id)
			return &s[i];
	struct q1_stick *p = !s[0].id ? &s[0] : !s[1].id ? &s[1] : s[0].t <= s[1].t ? &s[0] : &s[1];
	*p = (struct q1_stick){.id = id};
	return p;
}
