/*
 * q1wmrhal.h: the parts of q1wmrhal.c that need neither Meta's library nor the headset (tests/test_native.py builds
 * test_q1wmrhal.c on the PC): when a WMR controller is awake, and the exposure its LEDs need.
 */
#pragma once

#include <stdint.h>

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

/* Whether the Touch controller of hand h has to sleep: a WMR one has its place in SteamVR (driver_quest1's wmr_mode.h) */
static inline int q1wmr_hal_touch_off(const struct q1wmr_shm *s, int h, int64_t now)
{
	const struct q1wmr_controller *c = s ? &s->hand[h] : NULL;
	return c && __atomic_load_n(&c->touch_off, __ATOMIC_ACQUIRE) && __atomic_load_n(&c->connected, __ATOMIC_ACQUIRE) &&
	       now - __atomic_load_n(&c->time_ns, __ATOMIC_ACQUIRE) < Q1WMR_HAL_STALE_NS;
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
