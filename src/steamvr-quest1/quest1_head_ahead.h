// quest1_head_ahead.h: how the head goes on from the pose that SteamVR has, from driver_quest1 to the headset's own games (src/xr-ahead).
//
// driver_quest1 gives SteamVR the head's pose for the frame that vrcompositor makes next, without a velocity: vrcompositor has to draw with exactly the pose
// that Monado is told (XrBackend::LocateAhead). A game's picture is seen some three frames later than that, and it says so when it asks for the head: SteamVR
// can only give it the same pose. So a game drew for where the head had been 43 ms before its picture was seen (measured 2026-12-29). Monado's warp makes up
// for the head's turns, but not for its movement, and a picture turned by three frames ends before the view does, on the side one turns to.
#pragma once

#include <math.h>
#include <stdint.h>

#define Q1_AHEAD_PATH "/dev/shm/quest1-head-ahead"
#define Q1_AHEAD_MOST_NS 80000000ll //!< never further than this on from SteamVR's pose

struct q1_ahead_page
{
	uint32_t seq;      //!< odd while it is written
	uint32_t valid;    //!< 0: the head's velocity is not known
	int64_t reader_ns; //!< CLOCK_MONOTONIC, by who reads it: it is written while that is recent
	int64_t when_ns;   //!< CLOCK_MONOTONIC: the time that SteamVR's pose is the head's
	float vel[3], ang[3]; //!< m/s and rad/s at that time, in the head's own frame, so whatever SteamVR's room is
};

static inline void q1_ahead_turn(const float q[4], const float v[3], float o[3]) //!< q: x, y, z, w
{
	const float x = 2 * (q[1] * v[2] - q[2] * v[1]), y = 2 * (q[2] * v[0] - q[0] * v[2]), z = 2 * (q[0] * v[1] - q[1] * v[0]);
	const float r[3] = {v[0] + q[3] * x + q[1] * z - q[2] * y, v[1] + q[3] * y + q[2] * x - q[0] * z, v[2] + q[3] * z + q[0] * y - q[1] * x};
	o[0] = r[0], o[1] = r[1], o[2] = r[2];
}

static inline void q1_ahead_mul(const float a[4], const float b[4], float o[4])
{
	const float r[4] = {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
	                    a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
	o[0] = r[0], o[1] = r[1], o[2] = r[2], o[3] = r[3];
}

static inline void q1_ahead_back(const float q[4], float o[4]) { o[0] = -q[0], o[1] = -q[1], o[2] = -q[2], o[3] = q[3]; }

//! What the head does from SteamVR's pose to the time `at`, in the head's frame at that pose: a turn (x, y, z, w) and a way. False: nothing
static inline bool q1_ahead_step(const struct q1_ahead_page *p, int64_t at, float dq[4], float dp[3])
{
	int64_t ns = at - p->when_ns;
	if (!p->valid || ns <= 0 || ns > 1000000000ll) // (a time that far off is no picture's)
		return false;
	if (ns > Q1_AHEAD_MOST_NS)
		ns = Q1_AHEAD_MOST_NS;
	const float t = (float)ns * 1e-9f, w = sqrtf(p->ang[0] * p->ang[0] + p->ang[1] * p->ang[1] + p->ang[2] * p->ang[2]);
	const float half = w * t / 2, s = w > 1e-6f ? sinf(half) / w : t / 2;
	dq[0] = p->ang[0] * s, dq[1] = p->ang[1] * s, dq[2] = p->ang[2] * s, dq[3] = cosf(half);
	dp[0] = p->vel[0] * t, dp[1] = p->vel[1] * t, dp[2] = p->vel[2] * t;
	return true;
}
