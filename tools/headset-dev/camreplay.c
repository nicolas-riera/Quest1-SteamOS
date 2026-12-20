// SPDX-License-Identifier: MIT
/*
 * TEST ONLY. libq1camreplay: the bench's side inside Meta's trackingservice (docs/wmr-controllers.md, "A bench for
 * Meta's tracker"). Preloaded after camtap (LD_PRELOAD="libq1camtap.so libq1camreplay.so", a volatile drop-in for the
 * bench only), it hooks the same constructor camtap does (src/camtap/camtap.c: ScopedTransformImageData, the frame
 * set handed to Meta's engines) and, for CONTROLLER frame sets, points each camera's ImageData at the recorded
 * picture whose capture time, moved to now, is the live one's: `wmrrec play` (wmrrec.c) writes those pictures ahead
 * of time into REPLAY_RING (the camera ring layout, quest1_camera_ring.h). Without a recorded picture within
 * MATCH_NS the camera gets a black one: the live room never mixes in. HEADSET frames, timestamps, exposure: untouched.
 * camtap runs first and copies what this leaves, so its ring and its hold see the replayed pictures.
 *
 * Built like camtap (src/camtap/build.sh), against the device's bionic:
 *   gcc -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -shared -fPIC -mno-outline-atomics -nostdlib
 *     -fno-stack-protector -U_FORTIFY_SOURCE -fvisibility=hidden -Wl,-z,now -Wl,--no-undefined
 *     -Wl,--allow-shlib-undefined -o libq1camreplay.so camreplay.c $B/libc.so $B/libdl.so
 * Log: /data/local/tmp/camreplay.log (counts every 10 s).
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../../src/steamvr-quest1/quest1_camera_ring.h"

#define REPLAY_RING "/dev/shm/quest1-replay-ctl"
#define LOG_PATH "/data/local/tmp/camreplay.log"
/* "GAIN BLACK": the replayed pictures as (p - BLACK) * GAIN, read every 2 s; no file: as recorded. To try on the bench
 * what a shorter exposure or dimmer LEDs would give Meta's tracker (smaller blobs) without recording again. A saturated
 * pixel stays the brightest, so this only approximates a shorter exposure. */
#define GAIN_PATH "/data/local/tmp/camreplay.gain"
#define MATCH_NS 12000000ll /* half a frame period and some: frame sets are 33 ms apart */
#define POOL 8              /* frame sets whose pictures stay valid (Meta's engines hold an ImageData a short while) */

#define BIONIC_RTLD_NEXT ((void *)-1L)
#define SYM_CTOR \
	"_ZN3OVR15TrackingService10Transforms24ScopedTransformImageDataC1EN3gsl4spanIN5OSSDK7Sensors2v39ImageDataELm18446744073709551615EEERKNS_7Sensors8FrameSetERKNSt3__113unordered_mapINSA_9FrameTypeENSF_IjNSE_6vectorINSE_10shared_ptrINSA_11ImageBufferEEENSE_9allocatorISK_EEEENSE_4hashIjEENSE_8equal_toIjEENSL_INSE_4pairIKjSN_EEEEEENSO_ISG_EENSQ_ISG_EENSL_INSS_IKSG_SW_EEEEEE"
#define FS_FRAMES 0x18
#define FS_STRIDE 0x60
#define FS_COUNT 976
#define IMG_STRIDE 0x70
#define W 640
#define H 480

typedef void (*ctor_fn)(void *, size_t, void *, const void *, const void *);
static ctor_fn real_ctor;
static int log_fd = -1;

static int64_t now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void lg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void lg(const char *fmt, ...)
{
	if (log_fd < 0)
		return;
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	if (n > 0)
		(void)!write(log_fd, b, (size_t)(n < (int)sizeof(b) ? n : (int)sizeof(b) - 1));
}

__attribute__((constructor)) static void camreplay_init(void)
{
	log_fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	lg("camreplay: loaded in pid %d\n", getpid());
}

static const struct q1cam_ring_header *ring;
static ino_t ring_ino;
static int64_t ring_checked;

static const struct q1cam_ring_header *ring_get(int64_t now)
{
	if (now - ring_checked < 1000000000ll && ring)
		return ring;
	ring_checked = now;
	struct stat st;
	if (stat(REPLAY_RING, &st) != 0)
		return ring = NULL; /* the old mapping stays mapped: a reader may still be on it */
	if (ring && st.st_ino == ring_ino)
		return ring;
	int fd = open(REPLAY_RING, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return ring = NULL;
	void *p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	if (p == MAP_FAILED)
		return ring = NULL;
	const struct q1cam_ring_header *r = p;
	if (r->magic != Q1CAM_RING_MAGIC || r->slot_count != Q1CAM_RING_SLOTS ||
	    (size_t)st.st_size < r->header_size + (size_t)r->slot_count * r->slot_bytes) {
		munmap(p, (size_t)st.st_size);
		return ring = NULL;
	}
	ring_ino = st.st_ino;
	lg("camreplay: ring mapped\n");
	return ring = r;
}

/* the pictures handed to the engines: one set per live frame set, POOL of them in turn */
static uint8_t (*pool)[Q1CAM_MAX_CAMS][W * H];
static int64_t pool_capture[POOL];
static unsigned pool_next;
static uint8_t black[W * H];
static unsigned long long n_sets, n_matched, n_black, n_torn;
static uint8_t lut[256];
static int lut_on;
static int64_t lut_checked;
static void lut_update(int64_t now)
{
	if (now - lut_checked < 2000000000ll)
		return;
	lut_checked = now;
	float gain = 1, black = 0;
	int fd = open(GAIN_PATH, O_RDONLY | O_CLOEXEC);
	int on = 0;
	if (fd >= 0) {
		char b[64] = {0};
		const ssize_t n = read(fd, b, sizeof(b) - 1);
		close(fd);
		char *end = b;
		if (n > 0)
			gain = strtof(b, &end);
		on = end != b;
		if (on)
			black = strtof(end, NULL); /* glibc's sscanf is __isoc23_sscanf, which bionic lacks */
	}
	if (on != lut_on || on) {
		for (int i = 0; i < 256; i++) {
			float v = on ? ((float)i - black) * gain : (float)i;
			lut[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5f);
		}
		if (on != lut_on)
			lg("camreplay: pictures %s (gain %.3f, black %.1f)\n", on ? "scaled" : "as recorded", gain, black);
		lut_on = on;
	}
}
static int64_t d_sum, d_max; /* how far the matched recorded capture times were from the live ones */
static int64_t last_report;
static char fill_lock;

/* the pool entry for this live capture: filled once, the first engine's call; later calls of the same frame set reuse it */
static int fill(int64_t capture)
{
	for (int i = 0; i < POOL; i++)
		if (pool_capture[i] == capture)
			return i;
	const int64_t now = now_ns();
	const struct q1cam_ring_header *r = ring_get(now);
	int best = -1;
	int64_t best_d = MATCH_NS;
	if (r) {
		for (uint32_t k = 0; k < r->slot_count; k++) {
			const struct q1cam_ring_slot *s = &r->slot[k];
			int64_t d = s->capture_mono_ns - capture;
			d = d < 0 ? -d : d;
			if (!(s->seq & 1) && s->frame_type == Q1CAM_FRAME_CONTROLLER && d < best_d) {
				best_d = d;
				best = (int)k;
			}
		}
	}
	const int e = (int)(pool_next++ % POOL);
	pool_capture[e] = capture;
	n_sets++;
	int ok = 0;
	if (best >= 0) {
		const struct q1cam_ring_slot *s = &r->slot[best];
		const uint8_t *area = (const uint8_t *)r + r->header_size + (size_t)best * r->slot_bytes;
		const uint32_t s0 = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
		struct q1cam_ring_slot meta;
		memcpy(&meta, (const void *)s, sizeof(meta));
		memset(pool[e], 0, sizeof(pool[e]));
		for (uint32_t c = 0; c < meta.ncams && c < Q1CAM_MAX_CAMS; c++) {
			const struct q1cam_ring_cam *rc = &meta.cam[c];
			if (rc->present && rc->cam_id < Q1CAM_MAX_CAMS && rc->width == W && rc->height == H && rc->stride == W &&
			    (size_t)rc->offset + W * H <= r->slot_bytes)
				memcpy(pool[e][rc->cam_id], area + rc->offset, W * H);
		}
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		ok = s0 == __atomic_load_n(&s->seq, __ATOMIC_RELAXED) && !(s0 & 1);
		if (!ok)
			n_torn++;
		lut_update(now);
		if (ok && lut_on)
			for (int c = 0; c < Q1CAM_MAX_CAMS; c++)
				for (int i = 0; i < W * H; i++)
					pool[e][c][i] = lut[pool[e][c][i]];
	}
	if (ok) {
		n_matched++;
		d_sum += best_d;
		d_max = best_d > d_max ? best_d : d_max;
	}
	else {
		memset(pool[e], 0, sizeof(pool[e]));
		n_black++;
	}
	if (now - last_report > 10000000000ll) {
		lg("camreplay: %llu CONTROLLER frame sets, %llu replayed, %llu black (%llu torn), off by %.2f ms mean, %.2f max\n",
		   n_sets, n_matched, n_black, n_torn, n_matched ? (double)d_sum / (double)n_matched / 1e6 : 0.0,
		   (double)d_max / 1e6);
		last_report = now;
	}
	return e;
}

__attribute__((visibility("default"))) void replay_ctor(void *self, size_t n, void *span, const void *fs, const void *map) __asm__(SYM_CTOR);
void replay_ctor(void *self, size_t n, void *span, const void *fs, const void *map)
{
	if (!real_ctor) {
		real_ctor = (ctor_fn)dlsym(BIONIC_RTLD_NEXT, SYM_CTOR);
		lg("camreplay: real ctor %p\n", (void *)real_ctor);
	}
	real_ctor(self, n, span, fs, map);
	if (!pool) {
		pool = mmap(NULL, sizeof(*pool) * POOL, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (pool == MAP_FAILED) {
			pool = NULL;
			return;
		}
		for (int i = 0; i < POOL; i++)
			pool_capture[i] = -1;
	}
	const uint8_t *f = fs;
	unsigned count = f[FS_COUNT];
	if (count > n)
		count = (unsigned)n;
	int e = -1;
	for (unsigned i = 0; i < count; i++) {
		const uint8_t *fr = f + FS_FRAMES + (size_t)FS_STRIDE * i;
		uint8_t *id = (uint8_t *)span + (size_t)IMG_STRIDE * i;
		if (*(const uint32_t *)fr != Q1CAM_FRAME_CONTROLLER)
			continue;
		const uint32_t w = *(const uint32_t *)(fr + 4), h = *(const uint32_t *)(fr + 8), stride = *(const uint32_t *)(fr + 12);
		const uint32_t cam = *(const uint32_t *)(fr - 8);
		if (w != W || h != H || stride != W || cam >= Q1CAM_MAX_CAMS || !*(uint8_t **)(id + 104))
			continue;
		if (e < 0) {
			/* several engines' threads get the same frame set: one fills the pool entry, the others find it */
			while (__atomic_test_and_set(&fill_lock, __ATOMIC_ACQUIRE))
				;
			e = fill(*(const int64_t *)(fr + 72));
			__atomic_clear(&fill_lock, __ATOMIC_RELEASE);
		}
		*(uint8_t **)(id + 104) = e >= 0 ? pool[e][cam] : black;
	}
}
