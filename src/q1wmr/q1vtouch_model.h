/*
 * q1vtouch_model.h: the made-up Touch controller a WMR controller is for Meta's tracking (q1vtouch_shm.h,
 * docs/wmr-controllers.md "A Touch controller of our own for Meta's tracking"): one a hand, its id, its LEDs and its
 * calibration. Nothing in it comes from a real controller, so it needs none: not paired, not switched on once since the
 * start, not there at all.
 *
 * Read by q1wmrhal (in Meta's sensors HAL: lists it, gives its calibration) and by driver_quest1 (draws its LEDs).
 * It is for Meta's tracking service alone: whatever else reads the HAL's controllers leaves it out (q1vtouch_is_id).
 */
#ifndef Q1VTOUCH_MODEL_H
#define Q1VTOUCH_MODEL_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* "QWMR", then 1 for the left hand, 2 for the right one */
#define Q1VTOUCH_ID_BASE 0x51574d5200000000ull
#define Q1VTOUCH_ID(hand) (Q1VTOUCH_ID_BASE + 1 + (uint64_t)(hand))
static inline int q1vtouch_is_id(uint64_t id) { return id == Q1VTOUCH_ID(0) || id == Q1VTOUCH_ID(1); }

/* Whose a hand's controller is for Meta's service (q1track_shm.h, q1track_controller::id): 1 ours, 0 a real one, -1 there is
 * none. By the upper half, which is known to be the sensors HAL's (q1trackd finds the battery levels by it). */
static inline int q1vtouch_tracked(uint64_t id) { return !id ? -1 : id >> 32 == Q1VTOUCH_ID_BASE >> 32; }

/*
 * The LEDs: a ring of 15, as many as a Touch controller has, round the controller's z axis, 3 cm above its IMU. Meta's
 * tracker finds a controller by trying which of its LEDs the spots are, so what matters is that no part of the ring looks
 * like another part of it, nor like the other hand's (its mirror image). Chosen among 240 made at random (2026-12-23): put on
 * itself or on the other one in any wrong way, at most 4 of the 15 fall within 3 mm of one that faces the same way.
 * Each: the angle round the ring (degrees), the radius (mm), along the axis (mm), how far it leans toward the user (degrees).
 */
#define Q1VTOUCH_LEDS 15
static inline void q1vtouch_led(int hand, int i, float pos[3], float normal[3])
{
	static const short ring[Q1VTOUCH_LEDS][4] = {
		{-8, 43, -7, 33}, {31, 42, 10, 26}, {41, 47, -21, 24}, {80, 45, 15, 14}, {90, 47, -3, 25},
		{114, 44, 17, -1}, {149, 49, -9, 32}, {175, 48, 8, -2}, {192, 48, -10, 32}, {210, 43, 6, 16},
		{244, 45, -7, 17}, {258, 45, 9, 30}, {282, 48, -18, 3}, {312, 47, 12, 23}, {331, 43, -18, 38},
	};
	const float rad = 0.017453293f, a = ring[i][0] * rad, lean = ring[i][3] * rad, side = hand ? -1.0f : 1.0f;
	pos[0] = side * ring[i][1] * 1e-3f * cosf(a);
	pos[1] = ring[i][1] * 1e-3f * sinf(a) + 0.03f;
	pos[2] = ring[i][2] * 1e-3f;
	normal[0] = side * cosf(lean) * cosf(a);
	normal[1] = cosf(lean) * sinf(a);
	normal[2] = sinf(lean);
}

/*
 * How far from its direction a LED is seen, degrees: Meta's tracker is told that it shows within MAX and fully within FULL, and it is
 * drawn within DRAWN, between the two. They go together: told of more LEDs than show, the tracker's matching runs out of
 * time without a match (2026-12-20, the WMR controllers' own model: 14 or 15 expected, 6 or 7 there).
 */
#define Q1VTOUCH_MAX_DEG 85.0
#define Q1VTOUCH_FULL_DEG 80.0
#define Q1VTOUCH_DRAWN_DEG 82.0

/*
 * Its calibration, as a Touch controller gives its own (the fields' shapes: read on real ones, 2026-12-19 and 23). The IMU is
 * the frame's origin and its samples come corrected: identity matrices, no offsets. No lens: the LEDs are drawn where
 * they are. Returns the length, 0 when it does not fit.
 */
static inline size_t q1vtouch_calibration(int hand, char *buf, size_t size)
{
	size_t n = 0;
#define Q1VT_PUT(...) \
	do { \
		const int k = snprintf(buf + n, size - n, __VA_ARGS__); \
		if (k < 0 || (size_t)k >= size - n) \
			return 0; \
		n += (size_t)k; \
	} while (0)
	if (!size)
		return 0;
	Q1VT_PUT("{\"gyro_m\":[1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,1.0],\"acc_b\":[0.0,0.0,0.0],\"build_bash\":\"quest1-wmr\","
	         "\"TrackedObject\":{\"JsonVersion\":3,\"Lensing\":{\"Model0\":[4,0.0,0.0,0.0,0.0]},"
	         "\"GyroCalibration\":[1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0],\"ImuPosition\":[0.0,0.0,0.0],"
	         "\"ModelPoints\":{");
	for (int i = 0; i < Q1VTOUCH_LEDS; i++) {
		float p[3], d[3];
		q1vtouch_led(hand, i, p, d);
		Q1VT_PUT("%s\"Point%d\":[%.6f,%.6f,%.6f,%.5f,%.5f,%.5f,%.1f,%.1f,0.0]", i ? "," : "", i, (double)p[0], (double)p[1],
		         (double)p[2], (double)d[0], (double)d[1], (double)d[2], Q1VTOUCH_MAX_DEG, Q1VTOUCH_FULL_DEG);
	}
	Q1VT_PUT("},\"BuildBash\":\"quest1-wmr\",\"LedOnTime\":35,\"FlsVersion\":\"1.0.10\","
	         "\"AccCalibration\":[1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0]},"
	         "\"gyro_b\":[0.0,0.0,0.0],\"acc_m\":[1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,1.0]}");
#undef Q1VT_PUT
	return n;
}

#endif
