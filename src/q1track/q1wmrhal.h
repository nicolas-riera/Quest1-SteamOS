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
#define Q1WMR_HAL_MARK "q1wmr" /* in the calibration: tells ours from a Touch controller's in the HAL's cache */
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
 */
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
	for (uint32_t i = 0; i < leds; i++) {
		const float *p = c->led_pos[i], *d = c->led_normal[i];
		PUT("%s\"Point%u\":[%.6f,%.6f,%.6f,%.5f,%.5f,%.5f,85.0,80.0,0.0]", i ? "," : "", i, p[0], p[1], p[2], d[0],
		    d[1], d[2]);
	}
	PUT("}},\"gyro_m\":[1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,1.0],\"gyro_b\":[0.0,0.0,0.0],"
	    "\"acc_m\":[1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,1.0],\"acc_b\":[0.0,0.0,0.0],\"build_bash\":\"" Q1WMR_HAL_MARK "\"}");
#undef PUT
	return n;
}

/*
 * Whether a hand's WMR controller stands in Meta's device list, and asleep there. fresh: q1wmrd has it, with a sample in
 * the last second; resting: its firmware rests. A controller gone (switched off, out of range) is kept for KEEP_NS as a
 * sleeping one, as a Touch controller put down: Meta's tracking learns of a change in the device list only when the HAL
 * enumerates, about once a minute, so a controller switched off and on again was not followed for up to a minute after
 * it was back (2026-12-19, "No tracked objects initialized!!" until 21:54 for controllers back at 21:53:46). Kept, it is
 * followed again as soon as its IMU records are.
 */
#define Q1WMR_HAL_KEEP_NS 120000000000ll
static inline int q1wmr_hal_presence(int fresh, int resting, int was_on, int64_t since_fresh_ns, int *asleep)
{
	const int on = fresh || (was_on && since_fresh_ns < Q1WMR_HAL_KEEP_NS);
	*asleep = on && (!fresh || resting);
	return on;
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

/* The next sample due, at time *t (CLOCK_MONOTONIC), or 0 when the newest WMR sample was reached. */
static inline int q1wmr_feed_next(struct q1wmr_feed *f, const struct q1wmr_controller *c, int64_t *t, float accel[3],
                                  float gyro[3])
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
		const uint32_t n = __atomic_load_n(&c->imu_count, __ATOMIC_ACQUIRE);
		if (n == f->count)
			return 0;
		if (n - f->count > Q1WMR_IMU_RING / 2) { /* far behind, or another q1wmrd: from the newest one */
			f->count = n - 1;
			f->have = 0;
		}
		const struct q1wmr_imu_sample s = c->imu[f->count % Q1WMR_IMU_RING];
		f->count++;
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
