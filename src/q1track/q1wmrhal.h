/*
 * q1wmrhal.h: the parts of q1wmrhal.c that need neither Meta's library nor the headset (tests/test_native.py builds
 * test_q1wmrhal.c on the PC): when a WMR controller is awake, and the exposure its LEDs need.
 */
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "../q1wmr/q1vtouch_model.h"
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
	uint32_t type, subtype; /* SB_LCON, SB_JEDI; 1 left, 2 right */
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
enum { SB_REC_HEADSET_IMU = 0, SB_REC_CTRL_IMU = 3, SB_REC_CTRL_INPUT = 8, SB_REC_CTRL_11 = 11, SB_REC_CTRL_LOSS = 20, SB_REC_CTRL_ADC = 24 };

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

/* ---- a WMR controller as a Touch controller of Meta's tracking (src/q1wmr/q1vtouch_shm.h), from 2026-12-20 night. The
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

/* ---- the made-up Touch controller a WMR one is for Meta's tracking (src/q1wmr/q1vtouch_model.h, 2026-12-23). Until then a WMR
 * controller took the id, the information, the IMU calibration and the LED model of its hand's real Quest 1 one: none was
 * there for somebody without Touch controllers, nor after a restart until the real one had been switched on, and with a Quest 2
 * one paired too the wrong LEDs were drawn. ---- */

enum { SB_LCON = 2, SB_JEDI = 4 }; /* sb_device::type: a Quest 1 and a Quest 2 Touch controller */

/* The hand of a Touch controller's entry, -1 for anything else */
static inline int q1wmr_hal_hand(const struct sb_device *d)
{
	return (d->type == SB_LCON || d->type == SB_JEDI) && (d->subtype == 1 || d->subtype == 2) ? (int)d->subtype - 1 : -1;
}

/* Something is pressed: a button, or the trigger or the grip pulled at least halfway (the same rule as q1ctlpick.h) */
static inline int q1wmr_hal_down(const struct sb_input *d)
{
	return d->btn[0] || d->btn[1] || d->btn[2] || d->btn[3] || d->grip_raw <= 0.5f || d->trigger_raw <= 0.5f;
}

/* An entry as libsyncboss gives a paired controller that is not connected: its id, its type and its side (q1ctlpick.h) */
static inline void q1wmr_hal_off(struct sb_device *d)
{
	const struct sb_device k = {.id = d->id, .type = d->type, .subtype = d->subtype};
	*d = k;
}

/*
 * Ours, as libsyncboss would list it. Connected, Meta's software wants: the versions (its sensors HAL aborts without the expected
 * one, "Fragmented controller info", and drops the entry when the version is "(unknown)"; two that differ ask for an update) and
 * a serial number (trackingservice aborts without: "Serial number is unexpectedly empty"). The scales are a Touch
 * controller's. desc is what the HAL logs as "revision", which fakelogd takes for connected.
 */
static inline void q1wmr_hal_device(struct sb_device *d, int hand, int connected, int asleep)
{
	memset(d, 0, sizeof(*d));
	d->id = Q1VTOUCH_ID(hand);
	d->type = SB_LCON;
	d->subtype = (uint32_t)hand + 1;
	if (!connected)
		return;
	d->connected = d->fw_up_to_date = 1;
	d->asleep = (uint8_t)(asleep != 0);
	strcpy(d->desc, "0x08");
	strcpy(d->serial, hand ? "WMR-RIGHT" : "WMR-LEFT");
	strcpy(d->pcb_serial, hand ? "WMR-RIGHT" : "WMR-LEFT");
	strcpy(d->fw_version, "1.17.2"); /* the Touch firmware this libsyncboss expects */
	strcpy(d->fw_expected, "1.17.2");
	d->accel_scale = 1.0f / 2048;
	d->gyro_scale = 2000.0f / 32768;
	d->gyro_range = 2000;
	d->battery_percent = 100.0;
}

/*
 * libsyncboss' list (n entries, room for cap) as Meta's software gets it: ours on the hands it is on (gone: listed
 * disconnected for now), the real ones of those hands as not connected. listed: ours has been in the list, and stays in it,
 * disconnected, until the HAL restarts (a paired controller does not vanish). Returns how many; full: there is no room for a
 * hand's, whether it is on or not.
 */
struct q1wmr_ours {
	int on, gone, asleep, listed;
};
static inline int q1wmr_hal_list(struct sb_device *out, int n, int cap, struct q1wmr_ours o[2], int full[2])
{
	for (int i = 0; i < n; i++) {
		const int h = q1wmr_hal_hand(&out[i]);
		if (h >= 0 && o[h].on && out[i].connected)
			q1wmr_hal_off(&out[i]);
	}
	for (int h = 0; h < 2; h++) {
		full[h] = n >= cap;
		if (full[h] || (!o[h].on && !o[h].listed))
			continue;
		q1wmr_hal_device(&out[n++], h, o[h].on && !o[h].gone, o[h].asleep);
		o[h].listed = 1;
	}
	return n;
}

/* The HAL's cache file of a controller's calibration: the length in 8 bytes, little endian, then the text (read in its code, which
 * asks the controller for it at each list as long as the file is not there). 1 when it holds exactly text. */
static inline int q1wmr_hal_cached(const char *file, size_t n, const char *text, size_t len)
{
	uint64_t l = 0;
	for (int i = 0; n >= 8 && i < 8; i++)
		l |= (uint64_t)(uint8_t)file[i] << (8 * i);
	return n == len + 8 && l == len && !memcmp(file + 8, text, len);
}

/* A hand's stand-in as Meta's software is told of it (q1wmrhal's vt_update) */
struct q1wmr_vt {
	int on;             /* the WMR controller stands in */
	int64_t off_since;  /* since when it would be off, 0: it would not */
	int64_t gone_until; /* ours listed disconnected until then at least, as the stand-in begins; 0: listed */
	int shown;          /* the HAL's device thread was given a list with it disconnected since the stand-in began */
};
#define Q1WMR_HAL_OFF_NS 500000000ll  /* off once it has wanted to be for this long */
#define Q1WMR_HAL_GONE_NS 500000000ll /* listed disconnected for this long as it begins */

/* One look at a hand: why is 0 when everything a stand-in needs is there. 1 when what Meta's software is told changed.
 * - Off once it has wanted to be for 0.5 s: each time Meta's tracker gets the controller back it starts it over,
 *   so a moment's gap must not cost that (2026-12-20: one hand went off and on again every few seconds in use).
 * - Listed disconnected for 0.5 s as it begins: Meta's tracker then starts that controller over and looks for it in
 *   the frames (its engine keeps a controller's filters by id until its service ends; a disconnection is what makes them
 *   anew, a sleep does not: read in libtrackingengines, 2026-12-23). And until the HAL has been given that list: one busy
 *   for those 0.5 s never saw the disconnection (2026-12-20, 03d96b9's sandbox). */
static inline int q1wmr_hal_vt_step(struct q1wmr_vt *v, int why, int64_t now)
{
	if (!why || !v->on)
		v->off_since = 0;
	else if (!v->off_since)
		v->off_since = now;
	const int on = !why || (v->on && now - v->off_since < Q1WMR_HAL_OFF_NS);
	int told = on != v->on;
	if (on && !v->on)
		v->gone_until = now + Q1WMR_HAL_GONE_NS, v->shown = 0;
	if (!on)
		v->gone_until = 0;
	v->on = on;
	if (v->gone_until && v->shown && now >= v->gone_until) /* listed again, connected */
		v->gone_until = 0, told = 1;
	return told;
}
