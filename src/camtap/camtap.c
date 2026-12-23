// SPDX-License-Identifier: MIT
/*
 * libq1camtap: LD_PRELOAD shim for Meta's trackingservice (bionic) that copies the tracking
 * cameras' HEADSET frames into the shared-memory ring of quest1_camera_ring.h while Meta's
 * stack keeps owning SyncBoss and the cameras (docs/passthrough.md), and the CONTROLLER frames
 * (the short LED exposure) into a second ring of the same layout (Q1CAM_CTL_RING_PATH: the WMR
 * controllers' LEDs, docs/wmr-controllers.md).
 *
 * Hook: libsensorclientutils.so exports
 *   OVR::TrackingService::Transforms::ScopedTransformImageData::ScopedTransformImageData(
 *       gsl::span<OSSDK::Sensors::v3::ImageData>, OVR::Sensors::FrameSet const&, map const&)
 * which trackingservice calls for every frameset it hands to its engines. The constructor turns
 * the FrameSet's frames into ImageData entries (0x70 bytes each) whose +104 member points to the
 * pixels (the HAL's shared memory, valid while the object lives, i.e. after the original
 * constructor returned and until it is destroyed). We call the original, then copy the pixels.
 * No second client of the sensors HAL, no change to exposure or frame rate, head tracking
 * untouched.
 *
 * A WMR controller given to Meta's tracking as a Touch controller (src/q1wmr/q1vtouch_shm.h): a CONTROLLER frame set
 * waits here for its IMU (camtap_hold.h), then Meta's engines get a copy of the frames with the Touch controller's LEDs
 * drawn where the driver's tracker has the WMR controller (the pixel pointers of their ImageData set to the copy); the
 * ring keeps the frames as they came.
 *
 * Layouts (static analysis of UpdateFrame/ctor, system build 49845030443200410, aarch64):
 *   FrameSet: +0 u64 id/timestamp, frames at +0x18 + 0x60*i (count: u8 at +976)
 *     Frame(0x60): +0 u32 FrameType, +8 u32 pixel format, +12 u32 width, +16 u32 height,
 *                  +20 u32 stride?, +24 u32 byte offset in the ImageBuffer, ...
 *   ImageData (0x70): +0 u64, +8 u32 FrameType, +80.. dims, +96 u32 size, +104 u8* pixels.
 *
 * Knobs (environment of trackingservice): Q1CAMTAP_LOG=<path> (probe log), Q1CAMTAP_DUMP=<dir>
 * (write the first N framesets as PGM; test only), Q1CAMTAP_ALWAYS=1 (ignore the consumer
 * heartbeat). Normally frames are copied only while a consumer touches
 * /dev/shm/quest1-cameras.want (/dev/shm/quest1-ctlcams.want) at least every 3 s; with only a .times file touched the
 * slots hold the capture times without the pixels (q1wmrd).
 *
 * Built like q1trackd: plain C, glibc headers, linked against the device's bionic (build.sh).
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
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "../q1wmr/q1vtouch_hal_shm.h"
#include "../q1wmr/q1vtouch_shm.h"
#include "../q1wmr/q1wmr_shm.h"
#include "../steamvr-quest1/quest1_camera_ring.h"
#include "camtap_hold.h"
#include "camtap_pick.h"

#define BIONIC_RTLD_NEXT ((void *)-1L)
#define SYM_CTOR \
	"_ZN3OVR15TrackingService10Transforms24ScopedTransformImageDataC1EN3gsl4spanIN5OSSDK7Sensors2v39ImageDataELm18446744073709551615EEERKNS_7Sensors8FrameSetERKNSt3__113unordered_mapINSA_9FrameTypeENSF_IjNSE_6vectorINSE_10shared_ptrINSA_11ImageBufferEEENSE_9allocatorISK_EEEENSE_4hashIjEENSE_8equal_toIjEENSL_INSE_4pairIKjSN_EEEEEENSO_ISG_EENSQ_ISG_EENSL_INSS_IKSG_SW_EEEEEE"

#define FS_FRAMES 0x18
#define FS_STRIDE 0x60
#define FS_COUNT 976
#define IMG_STRIDE 0x70

static int log_fd = -1;
static const char *dump_dir;
static int always;
/* one ring per frame type: the HEADSET frames (passthrough) and the CONTROLLER frames (WMR LEDs) */
struct tap_ring
{
	const char *path;
	uint32_t type;
	struct q1cam_ring_header *ring;
	int64_t want_checked_ns;
	int want_on;
	int64_t last_ts; /* newest frame set written */
	int busy;
};
static struct tap_ring rings[2] = {{.path = Q1CAM_RING_DEFAULT_PATH, .type = Q1CAM_FRAME_HEADSET},
				   {.path = Q1CAM_CTL_RING_PATH, .type = Q1CAM_FRAME_CONTROLLER}};
static unsigned logged;

static int64_t now_ns(clockid_t c)
{
	struct timespec ts;
	clock_gettime(c, &ts);
	return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void lg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void lg(const char *fmt, ...)
{
	if (log_fd < 0)
		return;
	char b[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	if (n > 0)
		(void)!write(log_fd, b, (size_t)(n < (int)sizeof(b) ? n : (int)sizeof(b) - 1));
}

static void hex(const char *tag, const void *p, size_t n)
{
	char b[600];
	size_t o = (size_t)snprintf(b, sizeof(b), "%s", tag);
	for (size_t i = 0; i < n && o + 4 < sizeof(b); i++)
		o += (size_t)snprintf(b + o, sizeof(b) - o, "%02x%s", ((const uint8_t *)p)[i], (i & 3) == 3 ? " " : "");
	b[o++] = '\n';
	if (log_fd >= 0)
		(void)!write(log_fd, b, o);
}

__attribute__((constructor)) static void camtap_init(void)
{
	const char *l = getenv("Q1CAMTAP_LOG");
	if (l)
		log_fd = open(l, O_WRONLY | O_CREAT | O_APPEND, 0644);
	dump_dir = getenv("Q1CAMTAP_DUMP");
	always = getenv("Q1CAMTAP_ALWAYS") != NULL;
	lg("camtap: loaded in pid %d\n", getpid());
}

static int ring_open(struct tap_ring *r, uint32_t slot_bytes)
{
	if (r->ring)
		return 0;
	const char *path = r->path;
	size_t size = (size_t)q1cam_ring_file_size(slot_bytes);
	int fd = open(path, O_RDWR | O_CREAT, 0644);
	if (fd < 0)
		return -1;
	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		return -1;
	}
	void *m = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (m == MAP_FAILED)
		return -1;
	struct q1cam_ring_header *h = m;
	if (h->magic != Q1CAM_RING_MAGIC) {
		memset(h, 0, sizeof(*h));
		h->version = Q1CAM_RING_VERSION;
		h->header_size = sizeof(*h);
		h->slot_count = Q1CAM_RING_SLOTS;
		h->slot_bytes = slot_bytes;
		__atomic_store_n(&h->magic, Q1CAM_RING_MAGIC, __ATOMIC_RELEASE);
	}
	h->producer_pid = getpid();
	r->ring = h;
	return 0;
}

/* age in seconds of the last touch of <ring path><suffix>, -1 when there is no such file */
static long touched_ago(const struct tap_ring *r, const char *suffix)
{
	char p[64];
	struct stat st;
	snprintf(p, sizeof(p), "%s%s", r->path, suffix);
	if (stat(p, &st) != 0)
		return -1;
	long age = (long)(time(NULL) - st.st_mtime);
	return age < 0 ? 0 : age;
}

static int consumer_wants(struct tap_ring *r) /* Q1CAM_WANT_* */
{
	if (always)
		return Q1CAM_WANT_IMAGES;
	int64_t t = now_ns(CLOCK_MONOTONIC);
	if (t - r->want_checked_ns < 500000000)
		return r->want_on;
	r->want_checked_ns = t;
	r->want_on = q1cam_want(touched_ago(r, ".want"), touched_ago(r, ".times"));
	return r->want_on;
}

__attribute__((visibility("default"))) void tap_ctor(void *self, size_t n, void *span, const void *fs, const void *map) __asm__(SYM_CTOR);

typedef void (*ctor_fn)(void *, size_t, void *, const void *, const void *);
static ctor_fn real_ctor;

static void dump_pgm(unsigned idx, unsigned cam, const uint8_t *px, unsigned w, unsigned h, unsigned stride)
{
	char p[256];
	snprintf(p, sizeof(p), "%s/cam%u-%u.pgm", dump_dir, idx, cam);
	int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		return;
	char hd[64];
	int n = snprintf(hd, sizeof(hd), "P5\n%u %u\n255\n", w, h);
	(void)!write(fd, hd, (size_t)n);
	for (unsigned y = 0; y < h; y++)
		(void)!write(fd, px + (size_t)y * stride, w);
	close(fd);
}

/* A file another process makes (q1wmrd's, the driver's): mapped read-only, again when it is a new one; never unmapped
 * (another engine's thread may read the last one). Looked at once a second. */
struct shared_file {
	const char *path;
	size_t size;
	uint32_t magic, version;
	const void *map;
	dev_t dev;
	ino_t ino;
	int64_t checked;
};
static struct shared_file wmr_file = {.path = Q1WMR_SHM_PATH, .size = sizeof(struct q1wmr_shm), .magic = Q1WMR_SHM_MAGIC,
				     .version = Q1WMR_SHM_VERSION},
			  vt_file = {.path = Q1VTOUCH_SHM_PATH, .size = sizeof(struct q1vtouch_shm), .magic = Q1VTOUCH_MAGIC,
				     .version = Q1VTOUCH_VERSION},
			  hal_file = {.path = Q1VTHAL_SHM_PATH, .size = sizeof(struct q1vthal_shm), .magic = Q1VTHAL_MAGIC,
				      .version = Q1VTHAL_VERSION};

static const void *shared_map(struct shared_file *f, int64_t now)
{
	if (now - f->checked < 1000000000ll)
		return __atomic_load_n(&f->map, __ATOMIC_ACQUIRE);
	f->checked = now;
	struct stat st;
	if (stat(f->path, &st) || (size_t)st.st_size < f->size)
		return NULL;
	if (f->map && st.st_dev == f->dev && st.st_ino == f->ino)
		return f->map;
	int fd = open(f->path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return NULL;
	void *p = mmap(NULL, f->size, PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	if (p == MAP_FAILED)
		return NULL;
	const uint32_t *h = p; /* both files start with magic, version */
	if (__atomic_load_n(&h[0], __ATOMIC_ACQUIRE) != f->magic || h[1] != f->version) {
		munmap(p, f->size);
		return NULL;
	}
	f->dev = st.st_dev, f->ino = st.st_ino;
	__atomic_store_n(&f->map, p, __ATOMIC_RELEASE);
	return p;
}

/* a consistent copy of the driver's file, 0 when there is none (or it is being written all the time) */
static int vt_copy(struct q1vtouch_shm *out, int64_t now)
{
	const struct q1vtouch_shm *s = shared_map(&vt_file, now);
	if (!s)
		return 0;
	for (int tries = 0; tries < 4; tries++) {
		const uint32_t a = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
		if (a & 1)
			continue;
		memcpy(out, (const void *)s, sizeof(*out));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&s->seq, __ATOMIC_ACQUIRE) == a)
			return 1;
	}
	return 0;
}

/* No real Touch controller is connected: nothing in the camera's picture is for Meta's tracker (q1vtouch_base) */
static int vt_alone(int64_t now)
{
	struct q1vthal_shm s;
	return q1vthal_read(shared_map(&hal_file, now), &s) && q1vthal_real(&s, 0, now) == 0 && q1vthal_real(&s, 1, now) == 0;
}

static int64_t controller_capture(const uint8_t *f, unsigned count)
{
	for (unsigned i = 0; i < count && i < 16; i++) {
		const uint8_t *fr = f + FS_FRAMES + (size_t)FS_STRIDE * i;
		if (*(const uint32_t *)fr == Q1CAM_FRAME_CONTROLLER)
			return *(const int64_t *)(fr + 72);
	}
	return 0;
}

/* A CONTROLLER frame set waits until the IMU of the WMR controllers Meta's tracking follows has passed its capture
 * (camtap_hold.h). */
static void vt_hold(int64_t capture, const struct q1vtouch_shm *vt)
{
	const int64_t start = now_ns(CLOCK_MONOTONIC);
	const struct q1wmr_shm *s = shared_map(&wmr_file, start);
	if (!s || !capture)
		return;
	for (int64_t now = start;; now = now_ns(CLOCK_MONOTONIC)) {
		int64_t newest[2] = {0, 0};
		for (int h = 0; h < 2; h++) {
			const struct q1wmr_controller *c = &s->hand[h];
			if (q1vtouch_on(vt, h, now) && __atomic_load_n(&c->connected, __ATOMIC_ACQUIRE) &&
			    !__atomic_load_n(&c->asleep, __ATOMIC_ACQUIRE))
				newest[h] = __atomic_load_n(&c->time_ns, __ATOMIC_ACQUIRE);
		}
		if (!q1cam_hold(capture, newest, 2, now, now - start))
			return;
		const struct timespec ms = {0, 1000000};
		nanosleep(&ms, NULL);
	}
}

/* The copies Meta's engines get: three frame sets of four cameras, kept for the frame sets after (an engine may still
 * read one), made at the first use */
#define VT_SETS 3
static uint8_t *vt_buf;
static uint64_t vt_buf_fs[VT_SETS];
static unsigned vt_next;
static unsigned vt_drawn, vt_dark, vt_frames;

/* Meta's engines get the frames with the virtual Touch controllers' LEDs drawn (q1vtouch_shm.h), and nothing else without a real one */
static void vt_draw(void *span, const uint8_t *f, unsigned count, const struct q1vtouch_shm *vt, int64_t capture)
{
	const struct q1vtouch_set *set = q1vtouch_find(vt, capture);
	static uint64_t counted; /* frame sets counted once, whichever engines get them */
	if (*(const uint64_t *)f != counted)
		counted = *(const uint64_t *)f, vt_frames++;
	const int alone = vt_alone(now_ns(CLOCK_MONOTONIC));
	if (!set && !alone)
		return;
	if (!vt_buf) {
		void *p = mmap(NULL, (size_t)VT_SETS * 4 * 640 * 480, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (p == MAP_FAILED)
			return;
		vt_buf = p;
	}
	const uint64_t fs_id = *(const uint64_t *)f;
	unsigned k = VT_SETS, fresh = 0;
	for (unsigned i = 0; i < VT_SETS; i++)
		if (vt_buf_fs[i] == fs_id)
			k = i; /* drawn already for another engine */
	if (k == VT_SETS)
		k = vt_next, vt_next = (vt_next + 1) % VT_SETS, vt_buf_fs[k] = fs_id, fresh = 1;
	for (unsigned i = 0; i < count; i++) {
		const uint8_t *fr = f + FS_FRAMES + (size_t)FS_STRIDE * i;
		uint8_t *id = (uint8_t *)span + (size_t)IMG_STRIDE * i;
		const uint32_t type = *(const uint32_t *)fr, cam = *(const uint32_t *)(fr - 8);
		const uint32_t w = *(const uint32_t *)(fr + 4), h = *(const uint32_t *)(fr + 8), stride = *(const uint32_t *)(fr + 12);
		uint8_t *px = *(uint8_t **)(id + 104);
		if (type != Q1CAM_FRAME_CONTROLLER || !px || w != 640 || h != 480 || stride != 640 || cam >= 4)
			continue;
		uint8_t *b = vt_buf + ((size_t)k * 4 + cam) * 640 * 480;
		if (fresh) {
			q1vtouch_base(b, px, 640 * 480, alone);
			q1vtouch_draw(set, (int)cam, b, 640, 480, 640);
		}
		*(uint8_t **)(id + 104) = b;
	}
	vt_drawn += fresh && set;
	vt_dark += fresh && alone;
}

/* the original constructor, then a copy of the HEADSET or CONTROLLER pixels */
void tap_ctor(void *self, size_t n, void *span, const void *fs, const void *map)
{
	static unsigned calls;
	if (!real_ctor) {
		real_ctor = (ctor_fn)dlsym(BIONIC_RTLD_NEXT, SYM_CTOR);
		lg("camtap: real ctor %p\n", (void *)real_ctor);
	}
	if (calls++ < 3)
		lg("camtap: ctor call %u n=%zu\n", calls, n);
	const uint8_t *f = fs;
	unsigned count = f[FS_COUNT];
	if (count > n)
		count = (unsigned)n;
	/* a WMR controller given to Meta's tracking as a Touch one: the frame set waits for its IMU */
	struct q1vtouch_shm vt;
	const int64_t capture = controller_capture(f, count), t0 = now_ns(CLOCK_MONOTONIC);
	const int virt = capture && vt_copy(&vt, t0) && (q1vtouch_on(&vt, 0, t0) || q1vtouch_on(&vt, 1, t0));
	if (virt) {
		vt_hold(capture, &vt);
		vt_copy(&vt, now_ns(CLOCK_MONOTONIC)); /* the driver's newest for this capture */
	}
	real_ctor(self, n, span, fs, map);

	int probe = log_fd >= 0 && logged < 24;
	if (probe) {
		logged++;
		lg("ctor n=%zu count=%u fs=%p id=%llx\n", n, count, fs, (unsigned long long)*(const uint64_t *)f);
	}
	const int wr0 = consumer_wants(&rings[0]), wr1 = consumer_wants(&rings[1]);
	if (!probe && !dump_dir && !wr0 && !wr1)
		return;
	struct q1cam_ring_slot *slot = NULL;
	uint32_t write_seq = 1;
	uint8_t *slot_px = NULL;
	unsigned ncam = 0;
	/* several engines' callbacks get the same frameset: write each frameset once, newest only, into the ring of its
	 * type (HEADSET first, as before the CONTROLLER ring existed) */
	uint32_t types[16];
	unsigned nt = count < 16 ? count : 16, first = 0;
	for (unsigned i = 0; i < nt; i++)
		types[i] = *(const uint32_t *)(f + FS_FRAMES + (size_t)FS_STRIDE * i);
	const int pick = q1cam_pick_ring(types, nt, wr0, wr1, &first);
	struct tap_ring *r = pick < 0 ? NULL : &rings[pick];
	const int images = pick >= 0 && (pick ? wr1 : wr0) == Q1CAM_WANT_IMAGES;
	const int64_t ts = r ? *(const int64_t *)(f + FS_FRAMES + (size_t)FS_STRIDE * first + 72) : 0;
	int locked = 0;
	if (r && ts && ts > __atomic_load_n(&r->last_ts, __ATOMIC_ACQUIRE) &&
	    !__atomic_exchange_n(&r->busy, 1, __ATOMIC_ACQUIRE)) {
		locked = 1;
		__atomic_store_n(&r->last_ts, ts, __ATOMIC_RELEASE);
	}
	struct q1cam_ring_header *ring = NULL;
	if (locked && ring_open(r, Q1CAM_MAX_CAMS * 640 * 480) == 0) {
		ring = r->ring;
		uint32_t k = ring->write_count % ring->slot_count;
		slot = &ring->slot[k];
		slot_px = (uint8_t *)ring + ring->header_size + (size_t)k * ring->slot_bytes;
		/* odd: being written. Set, not incremented: a trackingservice stopped in the middle of a write (Meta's stack
		 * stopped for a sleep or a restart) left this slot odd, and each write after flipped it the wrong way, stable
		 * read as "being written": every reader dropped one frame set in four, up to 109 ms without a new picture in
		 * the passthrough (2026-12-18). */
		write_seq = slot->seq | 1;
		slot->seq = write_seq;
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		slot->frame_type = 0;
		memset(slot->cam, 0, sizeof(slot->cam));
		slot->capture_mono_ns = 0;
	}

	static unsigned dumped;
	for (unsigned i = 0; i < count; i++) {
		const uint8_t *fr = f + FS_FRAMES + (size_t)FS_STRIDE * i;
		const uint8_t *id = (const uint8_t *)span + (size_t)IMG_STRIDE * i;
		if (probe) {
			hex("  hdr ", fr - 8, 8);
			hex("  frame ", fr, FS_STRIDE);
			hex("  imgdata ", id, IMG_STRIDE);
		}
		uint32_t type = *(const uint32_t *)fr; /* HAL FrameType: 2 HEADSET, 3 CONTROLLER */
		uint32_t cam = *(const uint32_t *)(fr - 8); /* camera index in the frameset */
		const uint8_t *px = *(const uint8_t *const *)(id + 104);
		uint32_t w = *(const uint32_t *)(fr + 4), h = *(const uint32_t *)(fr + 8);
		uint32_t stride = *(const uint32_t *)(fr + 12);
		if (dump_dir && dumped < 16 && px && type == Q1CAM_FRAME_HEADSET && w == 640 && h == 480) {
			dump_pgm(dumped / 4, cam, px, w, h, stride);
			dumped++;
		}
		if (slot && type == r->type && px && w == 640 && h == 480 && stride == 640 &&
		    ncam < Q1CAM_MAX_CAMS) {
			if (images)
				memcpy(slot_px + (size_t)ncam * 640 * 480, px, 640 * 480);
			double ex = *(const double *)(fr + 48), gn = *(const double *)(fr + 56);
			slot->cam[ncam] = (struct q1cam_ring_cam){(uint32_t)images, cam < 4 ? cam : ncam, 640, 480, 640,
								   (uint32_t)(ncam * 640 * 480), (float)ex, (float)gn};
			if (!slot->capture_mono_ns)
				slot->capture_mono_ns = *(const int64_t *)(fr + 72);
			ncam++;
		}
	}
	if (slot) {
		slot->frame_type = ncam ? r->type : 0;
		slot->frameset = *(const uint64_t *)f;
		slot->arrival_mono_ns = now_ns(CLOCK_MONOTONIC);
		slot->ncams = ncam;
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		slot->seq = write_seq + 1; /* even: stable */
		if (ncam) {
			__atomic_add_fetch(&ring->write_count, 1, __ATOMIC_RELEASE);
			syscall(SYS_futex, &ring->write_count, 1 /* FUTEX_WAKE */, 0x7fffffff, NULL, NULL, 0);
		}
	}
	if (locked)
		__atomic_store_n(&r->busy, 0, __ATOMIC_RELEASE);
	/* after the ring's copy: ours keeps the frames as they came. Engines' threads may come at once: one at a time here. */
	static int vt_lock;
	if (virt) {
		while (__atomic_exchange_n(&vt_lock, 1, __ATOMIC_ACQUIRE)) {
			const struct timespec us = {0, 100000};
			nanosleep(&us, NULL);
		}
		vt_draw(span, f, count, &vt, capture);
		static int64_t said;
		const int64_t now = now_ns(CLOCK_MONOTONIC);
		if (now - said > 10000000000ll) {
			if (said)
				fprintf(stderr, "camtap: virtual Touch controllers: %u of %u CONTROLLER frame sets drawn in 10 s, %u with "
				        "nothing else in them\n", vt_drawn, vt_frames, vt_dark);
			said = now, vt_drawn = vt_dark = vt_frames = 0;
		}
		__atomic_store_n(&vt_lock, 0, __ATOMIC_RELEASE);
	}
}
