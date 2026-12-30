// test_place.cpp: a head that moves and turns evenly, asked for where it is then, and what SteamVR says of it before (place.h, quest1_head_ahead.h)
#undef NDEBUG
#include "place.h"

#include <cassert>
#include <cstdio>

static bool Same(const Place &a, const Place &b, float by = 1e-4f)
{
	float d = 0, dot = 0;
	for (int i = 0; i < 3; i++)
		d = fmaxf(d, fabsf(a.p[i] - b.p[i]));
	for (int i = 0; i < 4; i++)
		dot += a.q[i] * b.q[i];
	return d < by && fabsf(dot) > 1 - by;
}

int main()
{
	// a head that turns about the vertical at 2 rad/s and goes 0.5 m/s forward, along its own view
	q1_ahead_page p = {};
	p.valid = 1, p.when_ns = 1000000000, p.ang[1] = 2, p.vel[2] = -0.5f;
	Step s;
	assert(!q1_ahead_step(&p, p.when_ns, s.dq, s.dp) && !q1_ahead_step(&p, p.when_ns - 5, s.dq, s.dp));
	assert(!q1_ahead_step(&p, p.when_ns + 2000000000, s.dq, s.dp)); // no picture's time
	assert(q1_ahead_step(&p, p.when_ns + 40000000, s.dq, s.dp));
	assert(fabsf(2 * asinf(s.dq[1]) - 0.08f) < 1e-5f && fabsf(s.dp[2] + 0.02f) < 1e-6f);
	Step far;
	assert(q1_ahead_step(&p, p.when_ns + 500000000, far.dq, far.dp) && fabsf(far.dp[2] + 0.04f) < 1e-6f); // 80 ms at the most

	// SteamVR's room is turned and elsewhere: a quarter turn to the left, so forward is -x
	const float h = sqrtf(0.5f);
	const Place room = {{0, h, 0, h}, {3, 1.5f, -2}}, none = {{0, 0, 0, 1}, {0, 0, 0}};
	const Place on = HeadAhead(room, none, s);
	assert(fabsf(on.p[0] - (3 - 0.02f)) < 1e-5f && fabsf(on.p[2] + 2) < 1e-5f);

	// the eyes: 64 mm apart before and after, and their middle is the head
	Place eye[2] = {room * Place{{0, 0, 0, 1}, {-0.032f, 0, 0}}, room * Place{{0, 0, 0, 1}, {0.032f, 0, 0}}};
	EyesAhead(eye, s);
	assert(Same(eye[0], on * Place{{0, 0, 0, 1}, {-0.032f, 0, 0}}) && Same(eye[1], on * Place{{0, 0, 0, 1}, {0.032f, 0, 0}}));

	// a space that is a place in the head goes with it; and a thing that stands still, seen from the head, is where it is from the head that has moved on
	const Place in = {{h, 0, 0, h}, {0, 0.1f, -0.2f}}, thing = {{0, 0, h, h}, {1, 1, 1}};
	assert(Same(HeadAhead(room * in, in, s), on * in));
	assert(Same(SeenAhead(Back(room * in) * thing, in, s), Back(on * in) * thing));
	puts("the head, when the picture is seen");
	return 0;
}
