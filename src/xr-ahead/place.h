// place.h: a pose that SteamVR gave for the head, or for something seen from it, moved on by what the head does until then (xr_ahead.cpp; test_place.cpp)
#pragma once

#include "../steamvr-quest1/quest1_head_ahead.h"

struct Place
{
	float q[4], p[3]; //!< x, y, z, w
};

//! What the head does: q1_ahead_step's
struct Step
{
	float dq[4], dp[3];
	bool any = false;
};

inline Place operator*(const Place &a, const Place &b)
{
	Place r;
	q1_ahead_mul(a.q, b.q, r.q);
	q1_ahead_turn(a.q, b.p, r.p);
	for (int i = 0; i < 3; i++)
		r.p[i] += a.p[i];
	return r;
}

inline Place Back(const Place &a)
{
	Place r;
	q1_ahead_back(a.q, r.q);
	const float n[3] = {-a.p[0], -a.p[1], -a.p[2]};
	q1_ahead_turn(r.q, n, r.p);
	return r;
}

inline Place Of(const Step &s) { return {{s.dq[0], s.dq[1], s.dq[2], s.dq[3]}, {s.dp[0], s.dp[1], s.dp[2]}}; }

//! at: a place `in` the head
inline Place HeadAhead(const Place &at, const Place &in, const Step &s) { return at * Back(in) * Of(s) * in; }

//! seen: something, from a place `in` the head
inline Place SeenAhead(const Place &seen, const Place &in, const Step &s) { return Back(in) * Back(Of(s)) * in * seen; }

//! Both eyes: they go with the middle between them, and stay as far apart
inline void EyesAhead(Place eye[2], const Step &s)
{
	Place head = eye[0];
	for (int i = 0; i < 3; i++)
		head.p[i] = (eye[0].p[i] + eye[1].p[i]) / 2;
	const Place back = Back(head), on = head * Of(s);
	for (int e = 0; e < 2; e++)
		eye[e] = on * (back * eye[e]);
}
