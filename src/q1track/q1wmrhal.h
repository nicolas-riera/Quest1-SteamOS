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
_Static_assert(sizeof(struct sb_exposure) == 24, "libsyncboss layout");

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
 * The CONTROLLER frames' exposure while a WMR controller is awake. Meta's is made for the Touch LEDs, which flash 35 us
 * with a strong current: 40 us at gain 3-4. A WMR controller's LEDs are dimmer and lit 1 to 5 ms: Windows takes their
 * frames at 400 us and gain 16 (the defaults in Microsoft's driver, Camera\ExposureUs and Camera\Gain, read 2026-12-19).
 * Here 400 us, gain 4. The sensor takes up to gain 12; asked for 16 it keeps the setting it had, without an error.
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
