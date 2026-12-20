/*
 * q1wmrhal.h: the parts of q1wmrhal.c that need neither Meta's library nor the headset (tests/test_native.py builds
 * test_q1wmrhal.c on the PC): the controller calibration Meta's tracker reads, the WMR samples as its IMU records, and
 * the clock the two share.
 */
#pragma once

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../q1wmr/q1wmr_shm.h"

/* a stream record of libsyncboss (docs/controllers-native.md, section 3) */
struct sb_record {
	uint64_t seq;
	uint32_t type, pad;
	uint8_t data[96];
};
enum { SB_REC_HEADSET_IMU = 0, SB_REC_CTRL_IMU = 3, SB_REC_CTRL_INPUT = 8, SB_REC_CTRL_LOSS = 20, SB_REC_CTRL_ADC = 24 };

struct sb_imu {
	uint64_t id, ts_us;
	uint32_t aux;
	float accel[3], gyro[3]; /* m/s^2, rad/s */
	uint32_t pad;
};

struct sb_input {
	uint64_t id, ts_us;
	uint8_t btn[4], touch[5], prox[5];
	int16_t cap[5];
	float stick_x, stick_y, grip_raw, trigger_raw; /* grip and trigger: 1 = released */
	uint8_t battery, pad[7];
};

/* syncboss_input_device_info_t */
struct sb_device {
	uint64_t id;
	uint8_t connected, asleep, fw_up_to_date, pad;
	uint32_t type, subtype; /* 2 = LCON (a Touch controller); 1 left, 2 right */
	char desc[64], serial[16], pcb_serial[16], fw_version[64], fw_expected[64], imu_info[64];
	float accel_scale, gyro_scale;
	uint32_t gyro_range;
	double battery_percent;
};
/* syncboss_camera_set_controller_exposure_gain_tag()'s argument: one entry a camera */
struct sb_exposure {
	struct {
		uint16_t us, gain16; /* the gain in sixteenths */
		uint8_t other, pad;
	} cam[4];
};
_Static_assert(sizeof(struct sb_exposure) == 24, "libsyncboss layout");
_Static_assert(sizeof(struct sb_record) == 112 && sizeof(struct sb_imu) == 48 && sizeof(struct sb_input) == 64 &&
                   sizeof(struct sb_device) == 0x148,
               "libsyncboss layouts");

/*
 * The id a WMR controller has for Meta's software: the Touch controller's of its hand. trackingservice has one place a
 * hand, given when it starts to the paired controller it finds ("Device slot already populated", 2026-12-19), and
 * ignores any other that connects ("state change for unknown controller"). These two are for a headset without a paired
 * Touch controller on that hand; its logs and the battery file show the upper half: "WML", "WMR".
 */
/* In the calibration: tells ours from a Touch controller's in the HAL's cache. Its version changes with what the
 * calibration says, so that one of an older shim left in the cache is read again (Q1WMR_HAL_MARK_ANY: any of ours). */
#define Q1WMR_HAL_MARK_ANY "q1wmr"
#define Q1WMR_HAL_MARK Q1WMR_HAL_MARK_ANY "-2"
#define Q1WMR_HAL_ID_LEFT 0xd0574d4c00000001ull
#define Q1WMR_HAL_ID_RIGHT 0xd0574d5200000001ull

/*
 * The controller's calibration, in the JSON the Touch controllers carry (TrackedObject, JsonVersion 3; the keys and the
 * shapes of the fields read from a Touch controller's, 2026-12-19). One point per LED: position (m), direction, the
 * angle its light is seen within, the angle of full light, the index of its lens model. The WMR LEDs have no lens in
 * front of them: a model without any shift. Frame: q1wmr_shm.h's LED frame, whose origin is the IMU, so ImuPosition is
 * [0,0,0] whatever Meta's tracker takes it for (it reads it: "ImuPosition field has invalid size"). Until 2026-12-19 the
 * LEDs were given around the ring's centre with the IMU's offset in ImuPosition, first [0,0,0], then the accelerometer's
 * Rt.Translation itself (10 cm below the ring, wrong: the IMU is at -R^T t, as Microsoft's driver computes it); its
 * filter read the lever arm's acceleration as motion at every turn of the wrist. The samples are sent corrected, so the
 * IMU matrices are the identity. Returns the length, 0 when it does not fit.
 *
 * Only the LEDs on the ring's outer face are given, seen within 70 degrees of their direction. 2026-12-20, both
 * controllers on a table 27-29 cm from the headset, the blobs of each one's LEDs (lit minus hidden) fitted by a
 * brute-force P3P on the LED model and the cameras' factory calibration: 6/6 and 7/7 blobs at 0.24 and 0.49 px, the
 * pose checked in a second camera (4/4 and 3/3 within ~1 px), so the model is right. But the 14 LEDs on the ring's inner
 * face (their directions toward the ring's axis) were never seen, even facing a camera within 13-38 degrees: the near
 * side of the ring hides them. The outer ones were seen up to 65 degrees, not from 72. With all 32 LEDs and 85/80
 * degrees, Meta's tracker expected 14-15 LEDs where 6-7 showed, and its brute matching timed out "WITHOUT a match"
 * every time (MatchSuccess 0); given only the outer ones within 70 degrees, 60-100 % of the LEDs it expects show in
 * the four views of that test (30-45 % before). The inner LEDs' blobs, when they show (looking down into the ring),
 * are left unexplained, as a lamp is. A LED is outer when its direction points away from the ring's centre.
 * Checked live the same day: the right controller, held, matched in 67-100 % of the frames with 9-17 LEDs (never before).
 * Limit: the outer LEDs also lean toward the user, the inner ones away: pointed up or at the headset, a controller shows
 * mostly its inner LEDs and is lost.
 */
#define Q1WMR_HAL_LED_VISIBLE_DEG "70.0"
#define Q1WMR_HAL_LED_RELIABLE_DEG "60.0"
static inline int q1wmr_hal_led_outer(const struct q1wmr_controller *c, uint32_t i)
{
	const float *p = c->led_pos[i], *d = c->led_normal[i], *o = c->ring_pos;
	return (p[0] - o[0]) * d[0] + (p[1] - o[1]) * d[1] + (p[2] - o[2]) * d[2] > 0;
}
static inline size_t q1wmr_hal_calibration(const struct q1wmr_controller *c, char *buf, size_t size)
{
	size_t n = 0;
#define PUT(...) \
	do { \
		int k = snprintf(buf + n, size - n, __VA_ARGS__); \
		if (k < 0 || (size_t)k >= size - n) \
			return 0; \
		n += (size_t)k; \
	} while (0)
	if (!size)
		return 0;
	PUT("{\"TrackedObject\":{\"JsonVersion\":3,\"FlsVersion\":\"1.0.10\",\"BuildBash\":\"0\",\"LedOnTime\":35,"
	    "\"ImuPosition\":[0.0,0.0,0.0],");
	PUT("\"AccCalibration\":[1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0],"
	    "\"GyroCalibration\":[1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0],"
	    "\"Lensing\":{\"Model0\":[4,0.0,0.0,0.0,0.0]},\"ModelPoints\":{");
	uint32_t leds = c->led_count < Q1WMR_MAX_LEDS ? c->led_count : Q1WMR_MAX_LEDS;
	uint32_t given = 0;
	for (uint32_t i = 0; i < leds; i++) {
		if (!q1wmr_hal_led_outer(c, i))
			continue;
		const float *p = c->led_pos[i], *d = c->led_normal[i];
		PUT("%s\"Point%u\":[%.6f,%.6f,%.6f,%.5f,%.5f,%.5f," Q1WMR_HAL_LED_VISIBLE_DEG "," Q1WMR_HAL_LED_RELIABLE_DEG
		    ",0.0]",
		    given ? "," : "", given, p[0], p[1], p[2], d[0], d[1], d[2]);
		given++;
	}
	if (!given)
		return 0;
	PUT("}},\"gyro_m\":[1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,1.0],\"gyro_b\":[0.0,0.0,0.0],"
	    "\"acc_m\":[1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,1.0],\"acc_b\":[0.0,0.0,0.0],\"build_bash\":\"" Q1WMR_HAL_MARK "\"}");
#undef PUT
	return n;
}

/*
 * Whether a hand's WMR controller stands in Meta's device list, and asleep there. fresh: q1wmrd has it, with a sample in
 * the last second; resting: its firmware rests, or the driver hides it. A controller gone (switched off, out of range)
 * leaves the list at once, and its hand's Touch controller is free again.
 * 2026-12-19: a controller gone was kept 2 minutes as a sleeping one, because Meta's tracking seemed to see changes of
 * the list about once a minute. Kept, the WMR controller held its hand: a Touch controller switched on meanwhile was put
 * to sleep at each enumeration, and seen to disconnect at once (worn, 2026-12-19 22:17). The sandbox
 * (test_q1wmrhal_sim.c) fails on that keep; changes reach the HAL within 250 ms there.
 */
static inline int q1wmr_hal_presence(int fresh, int resting, int *asleep)
{
	*asleep = fresh && resting;
	return fresh;
}

/* What the accelerometer reads, in body axes: q1wmrd took gravity out in the orientation's frame (y up). */
static inline void q1wmr_hal_accel(const struct q1wmr_imu_sample *s, float out[3])
{
	const float w = s->q[0], x = s->q[1], y = s->q[2], z = s->q[3];
	const float a[3] = {s->lin_acc[0], s->lin_acc[1] + 9.80665f, s->lin_acc[2]};
	/* the transpose of the body -> world rotation */
	out[0] = (1 - 2 * (y * y + z * z)) * a[0] + 2 * (x * y + w * z) * a[1] + 2 * (x * z - w * y) * a[2];
	out[1] = 2 * (x * y - w * z) * a[0] + (1 - 2 * (x * x + z * z)) * a[1] + 2 * (y * z + w * x) * a[2];
	out[2] = 2 * (x * z + w * y) * a[0] + 2 * (y * z - w * x) * a[1] + (1 - 2 * (x * x + y * y)) * a[2];
}

/*
 * The CONTROLLER frames' exposure while a WMR controller is awake. Meta's is made for the Touch LEDs, which flash 35 us
 * with a strong current: 40 us at gain 3-4. A WMR controller's LEDs are dimmer and lit 1 to 5 ms: Windows takes their
 * frames at 400 us and gain 16 (the defaults in Microsoft's driver, Camera\ExposureUs and Camera\Gain, read 2026-12-19).
 * Here 400 us, gain 4: 39 to 46 LED points in every frame set at arm's length, saturated. The sensor takes up to gain 12;
 * asked for 16 it keeps the setting it had, without an error.
 */
#define Q1WMR_HAL_EXPOSURE_US 400
#define Q1WMR_HAL_GAIN16 64
static inline void q1wmr_hal_exposure(struct sb_exposure *e, int us, int gain16)
{
	for (int i = 0; i < 4; i++) {
		if (e->cam[i].us < us)
			e->cam[i].us = (uint16_t)us;
		if (e->cam[i].gain16 < gain16)
			e->cam[i].gain16 = (uint16_t)gain16;
	}
}

/*
 * SyncBoss' clock (the records' microseconds) against CLOCK_MONOTONIC, from the headset's own IMU records: the smallest
 * time from a sample to its arrival, over 2 to 4 s. The cameras' times are in the same clock.
 */
struct sb_clock {
	int64_t start, cur, prev; /* ns: the window's start, its smallest difference and the last window's */
	int have;                 /* windows known: 0, 1 (cur), 2 */
};
static inline void sb_clock_push(struct sb_clock *c, uint64_t ts_us, int64_t mono_ns)
{
	const int64_t d = mono_ns - (int64_t)ts_us * 1000;
	if (!c->have || mono_ns - c->start >= 2000000000ll) {
		c->prev = c->have ? c->cur : d;
		c->cur = d;
		c->start = mono_ns;
		c->have = c->have ? 2 : 1;
	} else if (d < c->cur) {
		c->cur = d;
	}
}
static inline int64_t sb_clock_offset(const struct sb_clock *c)
{
	return c->have == 2 && c->prev < c->cur ? c->prev : c->cur;
}

/*
 * The WMR samples (~115 a second) as the 500 a second a Touch controller sends: records every 2 ms of the samples'
 * time, each between the two samples around it. Nothing is made up past the newest sample.
 */
#define Q1WMR_HAL_STEP_NS 2000000ll
struct q1wmr_feed {
	uint32_t count;               /* samples of the ring taken so far (q1wmr_controller::imu_count) */
	struct q1wmr_imu_sample a, b; /* the last two */
	int have;                     /* how many of them are set */
	int64_t next;                 /* CLOCK_MONOTONIC time of the next record */
};

/*
 * The records are dated when their samples were taken. They reach Meta's tracker 9 to 18 ms later (Bluetooth), past the
 * 5 ms it waits for the IMU to reach a camera frame: camtap holds the CONTROLLER frame sets until the IMU is there
 * (src/camtap/camtap_hold.h). Until 2026-12-19 the records were dated ~6.7 ms late instead (the delay's 94th
 * percentile less the 5 ms): fewer frames dropped, but the IMU that much off the cameras, and lost at every fast move.
 */

/*
 * A sample is read under its slot's sequence counter, as q1wmrd writes it: a sample read while it was written could mix
 * one sample's time with another's values. Nor is a sample taken that is dated after now (plus Q1WMR_HAL_AHEAD_NS):
 * no writer can have it, and one such record ends a controller's IMU in Meta's tracker for good. It keeps the
 * newest time it was given and drops every record dated before it as "not increasing", so its attitude buffer stays
 * empty ("No attitude buffer entries for prediction") and the controller is never tracked again. Found on the replay
 * bench (2026-12-20): wmrrec play rewrites the whole slot under the counter, the recording's times first, and the shim
 * read one of them, from the recording's boot, 13106 s ahead (seen in trackingservice with gdb).
 */
#define Q1WMR_HAL_AHEAD_NS 100000000ll

/* The next sample due, at time *t (CLOCK_MONOTONIC), or 0 when the newest WMR sample was reached. now: CLOCK_MONOTONIC. */
static inline int q1wmr_feed_next(struct q1wmr_feed *f, const struct q1wmr_controller *c, int64_t now, int64_t *t,
                                  float accel[3], float gyro[3])
{
	for (;;) {
		if (f->have == 2 && f->next <= f->b.time_ns) {
			const int64_t span = f->b.time_ns - f->a.time_ns;
			const float u = span > 0 ? (float)(f->next - f->a.time_ns) / (float)span : 1.0f;
			float p[3], q[3];
			q1wmr_hal_accel(&f->a, p);
			q1wmr_hal_accel(&f->b, q);
			for (int i = 0; i < 3; i++) {
				accel[i] = p[i] + (q[i] - p[i]) * u;
				gyro[i] = f->a.gyro[i] + (f->b.gyro[i] - f->a.gyro[i]) * u;
			}
			*t = f->next;
			f->next += Q1WMR_HAL_STEP_NS;
			return 1;
		}
		const uint32_t seq = __atomic_load_n(&c->seq, __ATOMIC_ACQUIRE);
		if (seq & 1)
			return 0; /* being written: at the next call */
		const uint32_t n = __atomic_load_n(&c->imu_count, __ATOMIC_ACQUIRE);
		if (n == f->count)
			return 0;
		uint32_t count = f->count;
		const int behind = n - count > Q1WMR_IMU_RING / 2; /* far behind, or another q1wmrd: from the newest one */
		if (behind)
			count = n - 1;
		struct q1wmr_imu_sample s;
		memcpy(&s, (const void *)&c->imu[count % Q1WMR_IMU_RING], sizeof(s));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&c->seq, __ATOMIC_RELAXED) != seq)
			return 0; /* written meanwhile: read again at the next call */
		if (behind)
			f->have = 0;
		f->count = count + 1;
		if (s.time_ns > now + Q1WMR_HAL_AHEAD_NS)
			continue; /* from the future: see above */
		if (f->have && s.time_ns <= f->b.time_ns)
			continue; /* its clock was set back a little: never back in time */
		f->a = f->b;
		f->b = s;
		f->have = f->have ? 2 : 1;
		/* the first one, or after a pause (48 ms is what libsyncboss calls a stall): the records start again here */
		if (f->have == 1 || f->b.time_ns - f->a.time_ns > 48000000ll) {
			f->have = 1;
			f->next = s.time_ns;
		}
	}
}
