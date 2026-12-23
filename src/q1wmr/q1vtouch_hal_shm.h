/*
 * q1vtouch_hal_shm.h: what q1wmrhal (in Meta's sensors HAL) tells driver_quest1 of its made-up Touch controllers
 * (q1vtouch_model.h): when it had one in the list Meta's software gets, and of the hand's real Touch controllers whether one is
 * connected and when one was pressed.
 *
 * libossdk has one Touch controller a hand and does not say whose it is. Taken for a real one, ours made a WMR controller
 * alone look like "a Touch and a WMR one on the same side", which gives the WMR one SteamVR's other hand
 * (wmr_mode.h, WmrTakesOtherHand); and while ours is listed the real ones are listed as not connected, so only the HAL's
 * own list knows them. Nor does a press on one always come through Meta's software: q1trackd holds a controller's buttons back
 * until Meta's cameras have tracked it (its liveness()), and ours may not have been, just when the user wants the real one.
 *
 * One writer, readers copy under `seq` (odd while written). Plain C, the same layout for glibc and bionic on aarch64.
 * Times are CLOCK_MONOTONIC ns.
 */
#ifndef Q1VTOUCH_HAL_SHM_H
#define Q1VTOUCH_HAL_SHM_H

#include <stdint.h>
#include <string.h>

#ifndef Q1VTHAL_SHM_PATH
#define Q1VTHAL_SHM_PATH "/dev/shm/quest1-vtouch-hal"
#endif
#define Q1VTHAL_MAGIC 0x48415456u /* "VTAH" */
#define Q1VTHAL_VERSION 1u

struct q1vthal_shm {
	uint32_t magic, version;
	volatile uint32_t seq;
	uint32_t writer_pid;
	int64_t update_ns;  /* the last write: four times a second while the HAL runs */
	int64_t ours_ns[2]; /* the last time ours was, or was about to be, connected in the list; 0: never */
	uint32_t real[2];   /* a real Touch controller of that hand is connected (libsyncboss' own list) */
	int64_t down_ns[2]; /* the last time a real one had a button down, or its trigger or grip at least half pulled */
};

#define Q1VTHAL_STALE_NS 1000000000ll   /* a writer silent for this long is gone: real[] says nothing */
#define Q1VTHAL_SHOWN_NS 600000000ll    /* ours is the one Meta's software shows, up to this long after ours_ns */
#define Q1VTHAL_LINGER_NS 10000000000ll /* libossdk may still list ours for this long after ours_ns */

#define Q1VTHAL_DOWN_NS 150000000ll     /* pressed until this long after down_ns (its records come every 2 to 20 ms) */

/* A consistent copy into out; 0 when there is none */
static inline int q1vthal_read(const struct q1vthal_shm *s, struct q1vthal_shm *out)
{
	for (int k = 0; s && k < 4; k++) {
		const uint32_t a = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
		if (a & 1)
			continue;
		memcpy(out, (const void *)s, sizeof(*out));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&s->seq, __ATOMIC_ACQUIRE) == a)
			return out->magic == Q1VTHAL_MAGIC && out->version == Q1VTHAL_VERSION;
	}
	return 0;
}

/* Ours is the hand's controller for Meta's software now */
static inline int q1vthal_shown(const struct q1vthal_shm *s, int hand, int64_t now)
{
	return s && s->ours_ns[hand] && now - s->ours_ns[hand] < Q1VTHAL_SHOWN_NS;
}

/* The controller libossdk lists on this hand may be ours */
static inline int q1vthal_ours(const struct q1vthal_shm *s, int hand, int64_t now)
{
	return s && s->ours_ns[hand] && now - s->ours_ns[hand] < Q1VTHAL_LINGER_NS;
}

/* A real Touch controller is connected on this hand: 1, 0, or -1 when the HAL does not say */
static inline int q1vthal_real(const struct q1vthal_shm *s, int hand, int64_t now)
{
	return !s || now - s->update_ns >= Q1VTHAL_STALE_NS ? -1 : s->real[hand] != 0;
}

/* A real Touch controller of this hand is pressed (wmr_mode.h's hotswap: a button, not a touch) */
static inline int q1vthal_down(const struct q1vthal_shm *s, int hand, int64_t now)
{
	return s && s->down_ns[hand] && now - s->down_ns[hand] < Q1VTHAL_DOWN_NS;
}

#endif
