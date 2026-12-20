/*
 * q1wmrhal.h: the parts of q1wmrhal.c that need neither Meta's library nor the headset (tests/test_native.py builds
 * test_q1wmrhal.c on the PC): when a WMR controller is awake, and the exposure its LEDs need.
 */
#pragma once

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../q1wmr/q1wmr_shm.h"

/* syncboss_camera_set_controller_exposure_gain_tag()'s argument: one entry a camera */
struct sb_exposure {
	struct {
		uint16_t us, gain16; /* the gain in sixteenths */
		uint8_t other, pad;
	} cam[4];
};
/* syncboss_input_device_info_t */
struct sb_device {
	uint64_t id;
	uint8_t connected, asleep, fw_up_to_date, pad;
	uint32_t type, subtype; /* 2: a Touch controller; 1 left, 2 right */
	char desc[64], serial[16], pcb_serial[16], fw_version[64], fw_expected[64], imu_info[64];
	float accel_scale, gyro_scale;
	uint32_t gyro_range;
	double battery_percent;
};
_Static_assert(sizeof(struct sb_exposure) == 24 && sizeof(struct sb_device) == 0x148, "libsyncboss layout");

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

_Static_assert(sizeof(struct sb_record) == 112 && sizeof(struct sb_imu) == 48 && sizeof(struct sb_input) == 64,
               "libsyncboss layouts");

#define Q1WMR_HAL_STALE_NS 1000000000ll /* a controller without a sample for this long is gone (q1wmrd died) */

/* Whether a WMR controller is connected and not at rest. now: CLOCK_MONOTONIC. s: q1wmrd's memory, NULL without it */
static inline int q1wmr_hal_awake(const struct q1wmr_shm *s, int64_t now)
{
	for (int h = 0; s && h < 2; h++) {
		const struct q1wmr_controller *c = &s->hand[h];
		if (__atomic_load_n(&c->connected, __ATOMIC_ACQUIRE) && !__atomic_load_n(&c->asleep, __ATOMIC_ACQUIRE) &&
		    now - __atomic_load_n(&c->time_ns, __ATOMIC_ACQUIRE) < Q1WMR_HAL_STALE_NS)
			return 1;
	}
	return 0;
}

/*
 * The CONTROLLER frames' exposure while a WMR controller is awake: 400 us at gain 4, after Windows' own. Tried on
 * 2026-12-20: 60 us at gain 3 (nearly Meta's 38 us, against the sun). Worn, the LEDs then gave 4 to 7 DN at 1 m at
 * brightness 100 (against 415 to 516 at 400 us on the table, same flash phase): the left controller was never found
 * and the right one in 5 to 100 % of the frame sets ("tracks 5 % of the time", user). Sunlight is the blob finder's job
 * (wmr_blobs.h), not the exposure's.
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

/* ---- a WMR controller as Meta's Touch controller of its hand (src/q1wmr/q1vtouch_shm.h), from 2026-12-20 night. The
 * parts below were this library's from 2026-12-19 to 2026-12-20 (commit 03d96b9), when Meta's tracker followed the WMR
 * controllers on their own LED model; they were tested then on the replay bench and worn. ---- */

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

/*
 * A Touch controller's IMU calibration, from the calibration the sensors HAL keeps for it (its "AccCalibration" and
 * "GyroCalibration": 12 numbers each, a 3 x 3 matrix by rows then a bias; read 2026-12-20: both Touch controllers' are
 * axis swaps within 2 degrees, the biases 0.1 m/s^2 and 0.02 rad/s at most). Meta's tracker takes what a record says
 * through it into the model's frame: model = M raw + b. A WMR controller standing in for it gives its samples in the
 * model's frame (q1vtouch_shm.h: the model is drawn on the WMR controller's body frame), so the records carry
 * raw = M^-1 (model - b).
 */
struct q1wmr_imucal {
	double m[2][9], b[2][3]; /* [0] the accelerometer's, [1] the gyroscope's */
	double inv[2][9];
	int have;
};

/* 12 numbers after key in text, 0 when they are not there */
static inline int q1wmr_hal_numbers(const char *text, size_t len, const char *key, double out[12])
{
	const size_t kl = strlen(key);
	for (size_t i = 0; i + kl < len; i++) {
		if (memcmp(text + i, key, kl))
			continue;
		const char *p = memchr(text + i, '[', len - i);
		if (!p)
			return 0;
		p++;
		int k = 0;
		while (k < 12 && p < text + len && *p != ']') {
			char *e;
			const double v = strtod(p, &e);
			if (e == p) {
				p++;
				continue;
			}
			out[k++] = v;
			p = e;
		}
		return k == 12;
	}
	return 0;
}

static inline int q1wmr_hal_invert3(const double m[9], double out[9])
{
	const double det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
	if (fabs(det) < 1e-6)
		return 0;
	out[0] = (m[4] * m[8] - m[5] * m[7]) / det, out[1] = (m[2] * m[7] - m[1] * m[8]) / det, out[2] = (m[1] * m[5] - m[2] * m[4]) / det;
	out[3] = (m[5] * m[6] - m[3] * m[8]) / det, out[4] = (m[0] * m[8] - m[2] * m[6]) / det, out[5] = (m[2] * m[3] - m[0] * m[5]) / det;
	out[6] = (m[3] * m[7] - m[4] * m[6]) / det, out[7] = (m[1] * m[6] - m[0] * m[7]) / det, out[8] = (m[0] * m[4] - m[1] * m[3]) / det;
	return 1;
}

/* Reads both from a calibration (the HAL's cache file: a few bytes, then the JSON). 0 when one is missing. */
static inline int q1wmr_hal_imucal(const char *text, size_t len, struct q1wmr_imucal *c)
{
	memset(c, 0, sizeof(*c));
	const char *keys[2] = {"\"AccCalibration\"", "\"GyroCalibration\""};
	for (int k = 0; k < 2; k++) {
		double v[12];
		if (!q1wmr_hal_numbers(text, len, keys[k], v))
			return 0;
		memcpy(c->m[k], v, sizeof(c->m[k]));
		memcpy(c->b[k], v + 9, sizeof(c->b[k]));
		if (!q1wmr_hal_invert3(c->m[k], c->inv[k]))
			return 0;
	}
	c->have = 1;
	return 1;
}

/* What a record says for a reading in the model's frame (k: 0 the accelerometer, 1 the gyroscope) */
static inline void q1wmr_hal_to_raw(const struct q1wmr_imucal *c, int k, const float model[3], float raw[3])
{
	if (!c->have) {
		memcpy(raw, model, 3 * sizeof(float));
		return;
	}
	const double d[3] = {model[0] - c->b[k][0], model[1] - c->b[k][1], model[2] - c->b[k][2]};
	const double *n = c->inv[k];
	for (int i = 0; i < 3; i++)
		raw[i] = (float)(n[3 * i] * d[0] + n[3 * i + 1] * d[1] + n[3 * i + 2] * d[2]);
}

/* A Touch controller's information as libsyncboss lists it (versions, serials, IMU scales), kept for a stand-in. A Touch
 * controller not seen awake since libsyncboss started is listed with those fields empty, and listed connected so, Meta's
 * sensors HAL aborts ("Fragmented controller info ...; expected fw version empty"). 2026-12-20: Meta's stack restarted
 * while the WMR controllers stood in for Touch controllers put to sleep, the HAL aborted at once, and the cameras stayed
 * without frame sync until a sleep and wake of the stack. */
static inline int q1wmr_hal_info_full(const struct sb_device *d)
{
	return d->id && d->type == 2 && d->fw_version[0] && d->fw_expected[0];
}

/* Keeps d's information in cache (n slots: its own, else an empty one, else the first); 1 when the cache changed */
static inline int q1wmr_hal_info_keep(struct sb_device *cache, int n, const struct sb_device *d)
{
	if (!q1wmr_hal_info_full(d))
		return 0;
	int slot = -1;
	for (int i = 0; i < n && slot < 0; i++)
		if (cache[i].id == d->id)
			slot = i;
	for (int i = 0; i < n && slot < 0; i++)
		if (!cache[i].id)
			slot = i;
	if (slot < 0)
		slot = 0;
	struct sb_device k = *d;
	k.connected = k.asleep = 0, k.battery_percent = 0; /* the state is the list's, not the cache's */
	if (!memcmp(&cache[slot], &k, sizeof(k)))
		return 0;
	cache[slot] = k;
	return 1;
}

/* The cache's information for id, or 0 */
static inline const struct sb_device *q1wmr_hal_info_of(const struct sb_device *cache, int n, uint64_t id)
{
	for (int i = 0; i < n; i++)
		if (id && cache[i].id == id && q1wmr_hal_info_full(&cache[i]))
			return &cache[i];
	return 0;
}

/* d listed as the stand-in's Touch controller: connected, at rest as asleep says, its information from the cache when
 * libsyncboss has none; 0 (d untouched) without any */
static inline int q1wmr_hal_info_list(struct sb_device *d, const struct sb_device *info, int asleep)
{
	if (!q1wmr_hal_info_full(d)) {
		if (!info || info->id != d->id)
			return 0;
		const uint8_t connected = d->connected;
		const double battery = d->battery_percent;
		*d = *info;
		d->connected = connected, d->battery_percent = battery;
	}
	d->connected = 1;
	d->asleep = (uint8_t)asleep;
	return 1;
}

/* A hand's stand-in as Meta's software is told of it (q1wmrhal's vt_update) */
struct q1wmr_vt {
	int on;             /* the WMR controller stands in for the hand's Touch controller */
	int64_t off_since;  /* since when it would be off, 0: it would not */
	int64_t gone_until; /* the Touch controller listed disconnected until then, as the stand-in begins; 0: listed */
};
#define Q1WMR_HAL_OFF_NS 500000000ll  /* off once it has wanted to be for this long */
#define Q1WMR_HAL_GONE_NS 500000000ll /* listed disconnected for this long as it begins */

/* One look at a hand: why is 0 when everything a stand-in needs is there. 1 when what Meta's software is told changed.
 * - Off once it has wanted to be for 0.5 s: each time Meta's tracker gets the Touch controller back it starts it over,
 *   so a moment's gap must not cost that (2026-12-20: one hand went off and on again every few seconds in use).
 * - Listed disconnected for 0.5 s as it begins: Meta's tracker then starts that Touch controller over and looks for it in
 *   the frames. 2026-12-20: after the hotswap from the real one, it went on from where the real one was, 0.26 to 1.3 m
 *   from the WMR one, and never found the drawn LEDs. */
static inline int q1wmr_hal_vt_step(struct q1wmr_vt *v, int why, int64_t now)
{
	if (!why || !v->on)
		v->off_since = 0;
	else if (!v->off_since)
		v->off_since = now;
	const int on = !why || (v->on && now - v->off_since < Q1WMR_HAL_OFF_NS);
	int told = on != v->on;
	if (on && !v->on)
		v->gone_until = now + Q1WMR_HAL_GONE_NS;
	if (!on)
		v->gone_until = 0;
	v->on = on;
	if (v->gone_until && now >= v->gone_until) /* listed again, connected */
		v->gone_until = 0, told = 1;
	return told;
}
