/*
 * q1vtouch_shm.h: a WMR controller given to Meta's tracking as a Touch controller of our own (q1vtouch_model.h), so that Meta's
 * own tracker carries it on when ours loses it (docs/wmr-controllers.md, "Meta's prediction for a lost WMR controller").
 *
 * driver_quest1 (wmr.cpp) writes it, two of Meta's processes read it:
 * - q1wmrhal (the sensors HAL) lists that Touch controller while `on`, gives its calibration, and the WMR controller's IMU
 *   samples as its own;
 * - camtap (trackingservice) draws, into the CONTROLLER frames Meta's tracker gets, its LEDs where the
 *   driver's tracker has the WMR controller at that capture: Meta's tracker follows a Touch controller there. When the
 *   driver loses the controller nothing is drawn, and Meta's tracker goes on with it as with a Touch controller out of
 *   the cameras' sight; the driver then gives Meta's pose to SteamVR.
 *
 * One writer; readers take a consistent copy under `seq` (odd while written). Plain C, the same layout for glibc and
 * bionic on aarch64. Times are CLOCK_MONOTONIC ns; pixels are the 640 x 480 camera images'.
 */
#ifndef Q1VTOUCH_SHM_H
#define Q1VTOUCH_SHM_H

#include <math.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#ifndef Q1VTOUCH_SHM_PATH
#define Q1VTOUCH_SHM_PATH "/dev/shm/quest1-vtouch"
#endif
#define Q1VTOUCH_MAGIC 0x48435456u /* "VTCH" */
#define Q1VTOUCH_VERSION 1u
#define Q1VTOUCH_CAMS 4
#define Q1VTOUCH_BLOBS 40 /* a camera, both hands: a Touch controller shows 6 to 12 LEDs */
#define Q1VTOUCH_SETS 4
#define Q1VTOUCH_STALE_NS 300000000ll /* a writer silent this long is gone: nothing is on */

/* One LED to draw: a round spot, peak brightness above the picture, its standard deviation in pixels */
struct q1vtouch_blob {
	float x, y, peak, sigma;
};

/* What to draw in the CONTROLLER frame set captured at capture_ns (within Q1VTOUCH_MATCH_NS), per camera index */
struct q1vtouch_set {
	int64_t capture_ns;
	uint32_t count[Q1VTOUCH_CAMS];
	struct q1vtouch_blob blob[Q1VTOUCH_CAMS][Q1VTOUCH_BLOBS];
};
#define Q1VTOUCH_MATCH_NS 3000000ll

struct q1vtouch_shm {
	uint32_t magic, version;
	volatile uint32_t seq;
	uint32_t writer_pid;
	int64_t update_ns;          /* the writer's last write */
	uint32_t on[2];             /* this hand's WMR controller is our Touch controller for Meta's tracking */
	uint32_t pad;
	struct q1vtouch_set set[Q1VTOUCH_SETS]; /* the coming captures, newest last written at set_count - 1 */
	uint32_t set_count;
	uint32_t pad2;
};

/* The set for the capture at t in a consistent copy s, or 0 */
static inline const struct q1vtouch_set *q1vtouch_find(const struct q1vtouch_shm *s, int64_t t)
{
	const struct q1vtouch_set *best = 0;
	int64_t bd = Q1VTOUCH_MATCH_NS + 1;
	for (int i = 0; i < Q1VTOUCH_SETS; i++) {
		const int64_t d = s->set[i].capture_ns > t ? s->set[i].capture_ns - t : t - s->set[i].capture_ns;
		if (s->set[i].capture_ns && d < bd)
			bd = d, best = &s->set[i];
	}
	return best;
}

/* A consistent copy of s's header (all but the sets) into out, in at most tries reads; 0 when the writer was in it at
 * each. The header alone: a reader that wants on[] only has less to copy, so fewer copies cross a write. */
static inline int q1vtouch_read_head(const struct q1vtouch_shm *s, struct q1vtouch_shm *out, int tries)
{
	for (int k = 0; k < tries; k++) {
		const uint32_t a = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
		if (a & 1)
			continue;
		memcpy(out, (const void *)s, offsetof(struct q1vtouch_shm, set));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&s->seq, __ATOMIC_ACQUIRE) == a)
			return 1;
	}
	return 0;
}

/* Whether a reader keeps what it decided from its last copy: this one failed (the writer was in it), and the last good
 * one, at read_at, is not older than a writer may be silent. 2026-12-20: q1wmrhal took a failed copy for "nothing on",
 * and every few seconds both hands' stand-ins went off and on again; each time Meta's tracker started that Touch
 * controller over, its pose up to 0.4 m off ours. */
static inline int q1vtouch_keep(int have, int64_t now, int64_t read_at)
{
	return !have && read_at && now - read_at < Q1VTOUCH_STALE_NS;
}

/* Whether a hand is on in a copy read at now */
static inline int q1vtouch_on(const struct q1vtouch_shm *s, int hand, int64_t now)
{
	return s && s->magic == Q1VTOUCH_MAGIC && s->version == Q1VTOUCH_VERSION && now - s->update_ns < Q1VTOUCH_STALE_NS &&
	       hand >= 0 && hand < 2 && s->on[hand];
}

/* What our LEDs are drawn on: the camera's picture (n bytes), or with no real Touch controller on (alone) a dark one. The WMR controller's
 * own 32 LEDs are in the camera's: Meta's tracker saw them beside ours, and out of ours' sight, where nothing is drawn so that it
 * predicts, it put the Touch controller's ring on them and went on "tracking": the controller moved against its own IMU, up to 0.9 m
 * away as it went from one camera to the next (worn, 2026-12-23: "I accelerate and it does not, it struggles to catch up"). */
#define Q1VTOUCH_DARK 4
static inline void q1vtouch_base(uint8_t *out, const uint8_t *camera, size_t n, int alone)
{
	if (alone)
		memset(out, Q1VTOUCH_DARK, n);
	else
		memcpy(out, camera, n);
}

/* Draws the set's spots of camera cam into a w x h 8-bit picture (added, clamped at 255) */
static inline void q1vtouch_draw(const struct q1vtouch_set *set, int cam, uint8_t *px, int w, int h, int stride)
{
	if (!set || cam < 0 || cam >= Q1VTOUCH_CAMS)
		return;
	const uint32_t n = set->count[cam] < Q1VTOUCH_BLOBS ? set->count[cam] : Q1VTOUCH_BLOBS;
	for (uint32_t i = 0; i < n; i++) {
		const struct q1vtouch_blob *b = &set->blob[cam][i];
		const float s = b->sigma > 0.3f ? b->sigma : 0.3f, inv = 1.0f / (2 * s * s);
		const int r = (int)(3 * s + 1.5f);
		const int x0 = (int)b->x - r, x1 = (int)b->x + r, y0 = (int)b->y - r, y1 = (int)b->y + r;
		for (int y = y0 < 0 ? 0 : y0; y <= y1 && y < h; y++)
			for (int x = x0 < 0 ? 0 : x0; x <= x1 && x < w; x++) {
				const float dx = x - b->x, dy = y - b->y, e = (dx * dx + dy * dy) * inv;
				if (e > 9)
					continue;
				const float v = b->peak * expf(-e);
				const int p = px[y * stride + x] + (int)(v + 0.5f);
				px[y * stride + x] = (uint8_t)(p > 255 ? 255 : p);
			}
	}
}

#endif
