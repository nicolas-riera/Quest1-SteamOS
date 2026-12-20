// SPDX-License-Identifier: MIT
/*
 * TEST ONLY. wmrrec: records what Meta's controller tracker is given while WMR controllers are in use, for a bench that
 * replays it into Meta's tracker without anyone wearing the headset (docs/wmr-controllers.md, "A bench for Meta's
 * tracker"). Recorded, every CONTROLLER frame set camtap copies (the four cameras' pixels, lossless, with their capture
 * times, exposure and gain), q1wmrd's shared memory (the IMU samples as the shim hands them on, the buttons, the LED
 * model, rest and hidden flags, the LED brightness) and q1trackd's poses (the head, and the controllers as Meta's tracker
 * placed them, to compare a replay with).
 *
 *   wmrrec record OUT SECONDS [--ring P] [--wmr P] [--track P]   (at most 600 s; stops early when /userdata runs short)
 *   wmrrec info FILE                                              (what a recording holds, its gaps)
 *   wmrrec play FILE [--from S] [--seconds S] [--unhide] [--no-frames] [--no-lock] [--wmr P]
 *       q1wmrd's states into its shared memory (q1wmrd stopped, SteamVR stopped: the driver writes some fields) and the
 *       CONTROLLER pictures into /dev/shm/quest1-replay-ctl for camreplay.c in trackingservice, every time moved to
 *       now and locked in phase to the live CONTROLLER frame sets (camtap's ring; --no-lock: not); --unhide clears
 *       the driver's "hidden" flags of the recording.
 *
 * The recording shows the room at the controllers' short exposure (lamps, windows) and holds a head motion: it stays on
 * the headset (/userdata) and is deleted after its use, never copied into the repository (AGENTS.md, section 3).
 *
 * Built on the headset: gcc -std=gnu11 -O2 -Wall -Wextra -DWMRREC_ZSTD -pthread -o /run/wmrrec wmrrec.c -lzstd
 * Without WMRREC_ZSTD the frames are stored raw (the unit test, tools/headset-dev/test_wmrrec.c).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stddef.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#ifdef WMRREC_ZSTD
#include <zstd.h>
#endif

#include "../../src/q1track/q1track_shm.h"
#include "../../src/q1wmr/q1wmr_shm.h"
#include "../../src/steamvr-quest1/quest1_camera_ring.h"

#define WMRREC_MAGIC "Q1WMRREC"
#define WMRREC_VERSION 1u
#define WMRREC_MAX_SECONDS 600
#define WMRREC_MIN_FREE (4ull << 30) /* stop when the disk has less than this left */

enum { REC_FRAMES = 1, REC_WMR = 2, REC_TRACK = 3, REC_NOTE = 4 };
enum { PIX_RAW = 0, PIX_ZSTD = 1 };

struct wmrrec_file_header
{
	char magic[8];
	uint32_t version;
	uint32_t slot_size;  /* sizeof(struct q1cam_ring_slot) */
	uint32_t wmr_size;   /* sizeof(struct q1wmr_shm) */
	uint32_t track_size; /* sizeof(struct q1track_shm) */
	uint32_t wmr_version;
	uint32_t track_version;
	int64_t start_ns; /* CLOCK_MONOTONIC */
	int64_t start_realtime_s;
};
struct wmrrec_record
{
	uint32_t type;
	uint32_t len; /* of the payload that follows */
	int64_t t_ns; /* CLOCK_MONOTONIC when recorded */
};
/* REC_FRAMES: struct q1cam_ring_slot, then for each cam[i].present one wmrrec_pixels and its data */
struct wmrrec_pixels
{
	uint32_t method;   /* PIX_* */
	uint32_t raw_len;  /* width * height (rows packed, the stride dropped) */
	uint32_t data_len; /* bytes that follow */
	uint32_t _pad;
};

static int64_t now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void *map_ro(const char *path, size_t *size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return NULL;
	struct stat st;
	void *p = MAP_FAILED;
	if (fstat(fd, &st) == 0 && st.st_size > 0)
		p = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	if (p == MAP_FAILED)
		return NULL;
	*size = (size_t)st.st_size;
	return p;
}

static volatile sig_atomic_t stop_flag;
static void on_signal(int s)
{
	(void)s;
	stop_flag = 1;
}

struct writer
{
	FILE *f;
	int failed;
	uint64_t bytes;
};
static void put(struct writer *w, const void *p, size_t n)
{
	if (!w->failed && n && fwrite(p, 1, n, w->f) != n)
		w->failed = 1;
	w->bytes += n;
}
static void put_record(struct writer *w, uint32_t type, const void *p, size_t n)
{
	struct wmrrec_record r = {type, (uint32_t)n, now_ns()};
	put(w, &r, sizeof(r));
	put(w, p, n);
}
static void note(struct writer *w, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void note(struct writer *w, const char *fmt, ...)
{
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	if (n > 0)
		put_record(w, REC_NOTE, b, (size_t)(n < (int)sizeof(b) ? n : (int)sizeof(b) - 1));
	fprintf(stderr, "wmrrec: %s\n", b);
}

/* seqlock copies: 0 when the writer was busy throughout */
static int copy_wmr(const struct q1wmr_shm *s, struct q1wmr_shm *out)
{
	for (int tries = 0; tries < 50; tries++) {
		uint32_t a0 = __atomic_load_n(&s->hand[0].seq, __ATOMIC_ACQUIRE);
		uint32_t a1 = __atomic_load_n(&s->hand[1].seq, __ATOMIC_ACQUIRE);
		memcpy(out, (const void *)s, sizeof(*out));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (!(a0 & 1) && !(a1 & 1) && a0 == __atomic_load_n(&s->hand[0].seq, __ATOMIC_RELAXED) &&
		    a1 == __atomic_load_n(&s->hand[1].seq, __ATOMIC_RELAXED))
			return 1;
		usleep(100);
	}
	return 0;
}
static int copy_track(const struct q1track_shm *s, struct q1track_shm *out)
{
	for (int tries = 0; tries < 50; tries++) {
		uint32_t a = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
		memcpy(out, (const void *)s, sizeof(*out));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (!(a & 1) && a == __atomic_load_n(&s->seq, __ATOMIC_RELAXED))
			return 1;
		usleep(100);
	}
	return 0;
}

/* a consumer's heartbeat for camtap (quest1_camera_ring.h): without it the CONTROLLER slots carry no pixels */
static void touch_want(const char *ring_path)
{
	char p[512];
	snprintf(p, sizeof(p), "%s.want", ring_path);
	if (utimensat(AT_FDCWD, p, NULL, 0) != 0 && errno == ENOENT) {
		int fd = open(p, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		if (fd >= 0)
			close(fd);
	}
}

static int record(const char *out, double seconds, const char *ring_path, const char *wmr_path, const char *track_path,
		  uint64_t min_free)
{
	if (seconds <= 0 || seconds > WMRREC_MAX_SECONDS) {
		fprintf(stderr, "wmrrec: 0 < seconds <= %d\n", WMRREC_MAX_SECONDS);
		return 2;
	}
	struct writer w = {0};
	w.f = fopen(out, "wbx");
	if (!w.f) {
		fprintf(stderr, "wmrrec: %s: %s\n", out, strerror(errno));
		return 1;
	}
	static char iobuf[4 << 20];
	setvbuf(w.f, iobuf, _IOFBF, sizeof(iobuf));
	struct sigaction sa = {0};
	sa.sa_handler = on_signal;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);

	struct wmrrec_file_header h = {.version = WMRREC_VERSION,
				       .slot_size = sizeof(struct q1cam_ring_slot),
				       .wmr_size = sizeof(struct q1wmr_shm),
				       .track_size = sizeof(struct q1track_shm),
				       .wmr_version = Q1WMR_SHM_VERSION,
				       .track_version = Q1TRACK_VERSION,
				       .start_ns = now_ns(),
				       .start_realtime_s = (int64_t)time(NULL)};
	memcpy(h.magic, WMRREC_MAGIC, 8);
	put(&w, &h, sizeof(h));

	size_t ring_size = 0, wmr_size = 0, track_size = 0;
	const struct q1cam_ring_header *ring = NULL;
	const struct q1wmr_shm *wmr = NULL;
	const struct q1track_shm *track = NULL;
	uint8_t *pix = NULL;
#ifdef WMRREC_ZSTD
	uint8_t *zbuf = NULL;
	size_t zcap = 0;
#endif
	uint32_t last_wc = 0;
	uint64_t framesets = 0, lost = 0, torn = 0;
	int64_t work_max_ns = 0, work_sum_ns = 0; /* copy, compression and write of a frame set */
	uint32_t last_imu[2] = {0, 0};
	uint64_t last_updates = 0;
	int64_t last_wmr_ns = 0, last_track_ns = 0, last_touch_ns = 0, last_space_ns = 0;
	const int64_t t_end = h.start_ns + (int64_t)(seconds * 1e9);
	note(&w, "record %.1f s", seconds);
	touch_want(ring_path);
	last_touch_ns = now_ns();

	while (!stop_flag && !w.failed) {
		const int64_t t = now_ns();
		if (t >= t_end)
			break;
		if (t - last_touch_ns > 1000000000) {
			touch_want(ring_path);
			last_touch_ns = t;
		}
		if (t - last_space_ns > 2000000000) {
			struct statvfs sv;
			if (statvfs(out, &sv) == 0 && (uint64_t)sv.f_bavail * sv.f_frsize < min_free) {
				note(&w, "stopped: less than %llu MiB free", (unsigned long long)(min_free >> 20));
				break;
			}
			last_space_ns = t;
		}
		/* the files may appear (or be recreated) while recording */
		if (!ring) {
			ring = map_ro(ring_path, &ring_size);
			if (ring && (ring->magic != Q1CAM_RING_MAGIC || ring->slot_count != Q1CAM_RING_SLOTS ||
				     ring_size < ring->header_size + (size_t)ring->slot_count * ring->slot_bytes)) {
				munmap((void *)ring, ring_size);
				ring = NULL;
			}
			if (ring) {
				last_wc = __atomic_load_n(&ring->write_count, __ATOMIC_ACQUIRE);
				pix = realloc(pix, ring->slot_bytes);
			}
		}
		if (!wmr) {
			wmr = map_ro(wmr_path, &wmr_size);
			if (wmr && (wmr_size < sizeof(*wmr) || wmr->magic != Q1WMR_SHM_MAGIC || wmr->version != Q1WMR_SHM_VERSION)) {
				munmap((void *)wmr, wmr_size);
				wmr = NULL;
			}
		}
		if (!track) {
			track = map_ro(track_path, &track_size);
			if (track && (track_size < sizeof(*track) || track->magic != Q1TRACK_MAGIC)) {
				munmap((void *)track, track_size);
				track = NULL;
			}
		}

		int frames_now = 0;
		if (ring) {
			const uint32_t wc = __atomic_load_n(&ring->write_count, __ATOMIC_ACQUIRE);
			if (wc != last_wc) {
				if (wc - last_wc > 1)
					lost += wc - last_wc - 1; /* written over before we came: the recorder is too slow */
				last_wc = wc;
				const int64_t work0 = now_ns();
				const struct q1cam_ring_slot *sl = &ring->slot[(wc - 1) % ring->slot_count];
				const uint8_t *area = (const uint8_t *)ring + ring->header_size +
						      (size_t)((wc - 1) % ring->slot_count) * ring->slot_bytes;
				struct q1cam_ring_slot meta;
				const uint32_t s0 = __atomic_load_n(&sl->seq, __ATOMIC_ACQUIRE);
				memcpy(&meta, (const void *)sl, sizeof(meta));
				memcpy(pix, area, ring->slot_bytes);
				__atomic_thread_fence(__ATOMIC_ACQUIRE);
				if ((s0 & 1) || s0 != __atomic_load_n(&sl->seq, __ATOMIC_RELAXED) || meta.ncams > Q1CAM_MAX_CAMS) {
					torn++;
				} else {
					/* payload: the slot, then each present camera's packed rows */
					struct wmrrec_pixels px[Q1CAM_MAX_CAMS];
					const uint8_t *data[Q1CAM_MAX_CAMS];
					size_t payload = sizeof(meta);
					static uint8_t packed[Q1CAM_MAX_CAMS][640 * 480];
					for (uint32_t i = 0; i < meta.ncams; i++) {
						const struct q1cam_ring_cam *c = &meta.cam[i];
						if (!c->present)
							continue;
						const uint32_t raw = c->width * c->height;
						if (c->width > 640 || c->height > 480 || c->stride < c->width ||
						    (size_t)c->offset + (size_t)c->stride * (c->height - 1) + c->width > ring->slot_bytes) {
							meta.cam[i].present = 0; /* not ours to guess */
							continue;
						}
						for (uint32_t y = 0; y < c->height; y++)
							memcpy(packed[i] + (size_t)y * c->width, pix + c->offset + (size_t)y * c->stride, c->width);
						px[i] = (struct wmrrec_pixels){PIX_RAW, raw, raw, 0};
						data[i] = packed[i];
#ifdef WMRREC_ZSTD
						const size_t bound = ZSTD_compressBound(raw);
						if (zcap < bound * Q1CAM_MAX_CAMS) {
							zcap = bound * Q1CAM_MAX_CAMS;
							zbuf = realloc(zbuf, zcap);
						}
						uint8_t *z = zbuf + bound * i;
						const size_t zn = ZSTD_compress(z, bound, packed[i], raw, 1);
						if (!ZSTD_isError(zn) && zn < raw) {
							px[i] = (struct wmrrec_pixels){PIX_ZSTD, raw, (uint32_t)zn, 0};
							data[i] = z;
						}
#endif
						payload += sizeof(px[i]) + px[i].data_len;
					}
					struct wmrrec_record r = {REC_FRAMES, (uint32_t)payload, now_ns()};
					put(&w, &r, sizeof(r));
					put(&w, &meta, sizeof(meta));
					for (uint32_t i = 0; i < meta.ncams; i++)
						if (meta.cam[i].present) {
							put(&w, &px[i], sizeof(px[i]));
							put(&w, data[i], px[i].data_len);
						}
					framesets++;
					frames_now = 1;
					const int64_t work = now_ns() - work0;
					work_sum_ns += work;
					work_max_ns = work > work_max_ns ? work : work_max_ns;
				}
			}
		}
		/* q1wmrd's state with every frame set, and whenever new IMU samples came (the ring holds ~280 ms), 10 ms apart */
		if (wmr) {
			const uint32_t c0 = __atomic_load_n(&wmr->hand[0].imu_count, __ATOMIC_RELAXED);
			const uint32_t c1 = __atomic_load_n(&wmr->hand[1].imu_count, __ATOMIC_RELAXED);
			if (frames_now || ((c0 != last_imu[0] || c1 != last_imu[1]) && t - last_wmr_ns >= 10000000) ||
			    t - last_wmr_ns >= 200000000) {
				static struct q1wmr_shm copy;
				if (copy_wmr(wmr, &copy)) {
					put_record(&w, REC_WMR, &copy, sizeof(copy));
					last_imu[0] = copy.hand[0].imu_count;
					last_imu[1] = copy.hand[1].imu_count;
					last_wmr_ns = t;
				}
			}
		}
		/* Meta's poses through q1trackd, every 5 ms */
		if (track && t - last_track_ns >= 5000000 && track->updates != last_updates) {
			static struct q1track_shm copy;
			if (copy_track(track, &copy)) {
				put_record(&w, REC_TRACK, &copy, sizeof(copy));
				last_updates = copy.updates;
				last_track_ns = t;
			}
		}
		usleep(2000);
	}
	note(&w, "end: %llu frame sets, %llu lost, %llu torn, %.1f ms a frame set (max %.1f)%s%s", (unsigned long long)framesets,
	     (unsigned long long)lost, (unsigned long long)torn, framesets ? (double)work_sum_ns / framesets / 1e6 : 0.0,
	     (double)work_max_ns / 1e6, stop_flag ? ", signal" : "", w.failed ? ", write error" : "");
	if (fflush(w.f) != 0 || fsync(fileno(w.f)) != 0)
		w.failed = 1;
	fclose(w.f);
	free(pix);
#ifdef WMRREC_ZSTD
	free(zbuf);
#endif
	fprintf(stderr, "wmrrec: %s: %.1f MB\n", out, (double)w.bytes / 1e6);
	return w.failed ? 1 : 0;
}

/* ---- play: the recording into q1wmrd's shared memory and the replay ring, dated again from now ------------------ */

#define WMRREC_REPLAY_RING "/dev/shm/quest1-replay-ctl" /* read by camreplay.c inside trackingservice */
#define PLAY_FRAME_LEAD_NS 50000000ll                   /* pictures this far ahead of their (moved) capture time */

static void *create_shared(const char *path, size_t size, mode_t mode)
{
	char tmp[512];
	snprintf(tmp, sizeof(tmp), "%s.new", path);
	unlink(tmp);
	int fd = open(tmp, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, mode);
	if (fd < 0 || ftruncate(fd, (off_t)size) != 0 || fchmod(fd, mode) != 0) {
		if (fd >= 0)
			close(fd);
		return NULL;
	}
	void *m = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (m == MAP_FAILED || rename(tmp, path) != 0)
		return NULL;
	return m;
}

static void redate(int64_t *t, int64_t offset)
{
	if (*t)
		*t += offset;
}

/* one recorded state of q1wmrd's two slots, as q1wmrd writes them (under each slot's sequence counter) */
static void put_wmr(struct q1wmr_shm *shm, const struct q1wmr_shm *rec, int64_t offset, int unhide)
{
	for (int k = 0; k < 2; k++) {
		struct q1wmr_controller *c = &shm->hand[k];
		const struct q1wmr_controller *r = &rec->hand[k];
		__atomic_store_n(&c->seq, c->seq | 1, __ATOMIC_RELEASE);
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		const uint32_t hseq = c->haptic_seq;
		const float hamp = c->haptic_amplitude, hsec = c->haptic_seconds;
		memcpy((uint8_t *)c + offsetof(struct q1wmr_controller, connected), (const uint8_t *)r + offsetof(struct q1wmr_controller, connected),
		       sizeof(*c) - offsetof(struct q1wmr_controller, connected));
		c->haptic_seq = hseq; /* the driver's, if it runs */
		c->haptic_amplitude = hamp;
		c->haptic_seconds = hsec;
		if (unhide)
			c->touch_off = 0;
		redate(&c->time_ns, offset);
		redate(&c->led_exposure_ns, offset);
		for (int i = 0; i < Q1WMR_LED_RING; i++)
			redate(&c->led_sent[i].exposure_ns, offset);
		for (int i = 0; i < Q1WMR_IMU_RING; i++)
			redate(&c->imu[i].time_ns, offset);
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		__atomic_store_n(&c->seq, (c->seq | 1) + 1, __ATOMIC_RELEASE);
	}
}

/* one recorded frame set into the replay ring, its times moved by offset */
static int put_frames(struct q1cam_ring_header *ring, const uint8_t *data, uint32_t len, int64_t offset)
{
	struct q1cam_ring_slot meta;
	if (len < sizeof(meta))
		return 0;
	memcpy(&meta, data, sizeof(meta));
	const uint32_t k = ring->write_count % ring->slot_count;
	struct q1cam_ring_slot *s = &ring->slot[k];
	uint8_t *area = (uint8_t *)ring + ring->header_size + (size_t)k * ring->slot_bytes;
	__atomic_store_n(&s->seq, s->seq | 1, __ATOMIC_RELEASE);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	size_t o = sizeof(meta);
	uint32_t n = 0;
	for (uint32_t i = 0; i < meta.ncams && i < Q1CAM_MAX_CAMS; i++) {
		if (!meta.cam[i].present)
			continue;
		struct wmrrec_pixels px;
		if (o + sizeof(px) > len)
			break;
		memcpy(&px, data + o, sizeof(px));
		o += sizeof(px);
		if (o + px.data_len > len || px.raw_len != 640 * 480 || n >= Q1CAM_MAX_CAMS)
			break;
		uint8_t *dst = area + (size_t)n * 640 * 480;
		int ok = 0;
		if (px.method == PIX_RAW && px.data_len == px.raw_len) {
			memcpy(dst, data + o, px.raw_len);
			ok = 1;
		}
#ifdef WMRREC_ZSTD
		else if (px.method == PIX_ZSTD)
			ok = ZSTD_decompress(dst, px.raw_len, data + o, px.data_len) == px.raw_len;
#endif
		o += px.data_len;
		if (!ok)
			continue;
		s->cam[n] = meta.cam[i];
		s->cam[n].offset = n * 640 * 480;
		s->cam[n].stride = 640;
		n++;
	}
	s->frame_type = meta.frame_type;
	s->frameset = meta.frameset;
	s->capture_mono_ns = meta.capture_mono_ns + offset;
	s->arrival_mono_ns = meta.arrival_mono_ns + offset;
	s->ncams = n;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	__atomic_store_n(&s->seq, (s->seq | 1) + 1, __ATOMIC_RELEASE);
	__atomic_add_fetch(&ring->write_count, 1, __ATOMIC_RELEASE);
	return n > 0;
}

/*
 * The phase lock. camreplay gives each live CONTROLLER frame set the recorded one nearest in time (within 12 ms), so
 * without a lock the pictures were up to 12 ms off the live capture time Meta's tracker dates them with, while the IMU
 * samples kept the recording's timing: a still controller was found, a moving one never (2026-12-20, replays 5-13).
 * The play reads the live capture times in camtap's CONTROLLER ring (it asks for them by its .times file, as q1wmrd
 * does) and moves both streams by g_phase so that the recorded capture times fall on the live ones: once before it
 * starts, then by small steps as the two cameras' clocks drift.
 */
static const struct q1cam_ring_header *live_ring;
static int64_t g_phase; /* ns added to the offset by both streams */
static int64_t live_asked;
static const char *live_path; /* camtap's CONTROLLER ring, NULL: no lock */

static void live_ask(void)
{
	if (!live_path)
		return;
	const int64_t t = now_ns();
	if (t - live_asked < 1000000000ll)
		return;
	live_asked = t;
	char times[256];
	snprintf(times, sizeof(times), "%s.times", live_path);
	int fd = open(times, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	if (fd >= 0) {
		futimens(fd, NULL);
		close(fd);
	}
	if (!live_ring) {
		size_t size = 0;
		const struct q1cam_ring_header *r = map_ro(live_path, &size);
		if (r && size >= sizeof(*r) && r->magic == Q1CAM_RING_MAGIC && r->slot_count == Q1CAM_RING_SLOTS)
			live_ring = r;
		else if (r)
			munmap((void *)r, size);
	}
}

/* the newest live CONTROLLER capture time and the period between them (median of the ring's), 0 when unknown */
static int live_times(int64_t *newest, int64_t *period)
{
	if (!live_ring)
		return 0;
	int64_t t[Q1CAM_RING_SLOTS];
	int n = 0;
	for (int k = 0; k < Q1CAM_RING_SLOTS; k++) {
		const struct q1cam_ring_slot *s = &live_ring->slot[k];
		const uint32_t s0 = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
		const int64_t c = s->capture_mono_ns;
		const uint32_t type = s->frame_type;
		if (!(s0 & 1) && s0 == __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE) && type == Q1CAM_FRAME_CONTROLLER && c > 0)
			t[n++] = c;
	}
	if (n < 2)
		return 0;
	for (int i = 1; i < n; i++)
		for (int j = i; j > 0 && t[j] < t[j - 1]; j--) {
			const int64_t x = t[j];
			t[j] = t[j - 1];
			t[j - 1] = x;
		}
	if (now_ns() - t[n - 1] > 200000000ll)
		return 0; /* not fresh: camtap does not write it (yet) */
	int64_t d[Q1CAM_RING_SLOTS];
	for (int i = 1; i < n; i++)
		d[i - 1] = t[i] - t[i - 1];
	for (int i = 1; i < n - 1; i++)
		for (int j = i; j > 0 && d[j] < d[j - 1]; j--) {
			const int64_t x = d[j];
			d[j] = d[j - 1];
			d[j - 1] = x;
		}
	const int64_t p = d[(n - 1) / 2];
	if (p < 20000000ll || p > 50000000ll)
		return 0;
	*newest = t[n - 1];
	*period = p;
	return 1;
}

/* how far a recorded capture time, moved by offset and the phase, is from the nearest live one: live - moved */
static int phase_error(int64_t capture, int64_t offset, int64_t *err)
{
	int64_t newest, period;
	if (!live_times(&newest, &period))
		return 0;
	const int64_t target = capture + offset + __atomic_load_n(&g_phase, __ATOMIC_ACQUIRE);
	const int64_t k = (target - newest + (target >= newest ? period / 2 : -period / 2)) / period;
	*err = newest + k * period - target;
	return 1;
}

/* one kind of record (REC_WMR or REC_FRAMES) of a recording, played on its own thread: a frame set's decompression
 * must not hold back the IMU samples, whose timing against the pictures is what Meta's tracker reacts to */
struct play_stream
{
	const char *path;
	long start_pos;
	uint32_t type;
	int64_t offset, t_stop;
	struct q1wmr_shm *shm;
	struct q1cam_ring_header *ring;
	int unhide, lock;
	uint64_t played, late;
	int64_t late_max;
};

static void *play_stream_run(void *arg)
{
	struct play_stream *ps = arg;
	FILE *f = fopen(ps->path, "rb");
	if (!f || fseek(f, ps->start_pos, SEEK_SET) != 0)
		return NULL;
	uint8_t *buf = malloc(8 << 20);
	struct wmrrec_record r;
	while (!stop_flag && buf && fread(&r, sizeof(r), 1, f) == 1) {
		if (r.type != ps->type || r.len > (8u << 20)) {
			if (fseek(f, r.len, SEEK_CUR) != 0)
				break;
			continue;
		}
		if (fread(buf, 1, r.len, f) != r.len)
			break;
		int64_t when;
		if (r.type == REC_WMR && r.len == sizeof(struct q1wmr_shm))
			when = r.t_ns + ps->offset + __atomic_load_n(&g_phase, __ATOMIC_ACQUIRE);
		else if (r.type == REC_FRAMES && r.len >= sizeof(struct q1cam_ring_slot)) {
			const int64_t capture = ((const struct q1cam_ring_slot *)buf)->capture_mono_ns;
			int64_t e;
			live_ask();
			if (ps->lock && phase_error(capture, ps->offset, &e)) {
				/* a quarter of the error a frame set, 1 ms at most: the IMU samples move with it */
				e /= 4;
				e = e > 1000000 ? 1000000 : e < -1000000 ? -1000000 : e;
				__atomic_add_fetch(&g_phase, e, __ATOMIC_ACQ_REL);
			}
			when = capture + ps->offset + __atomic_load_n(&g_phase, __ATOMIC_ACQUIRE) - PLAY_FRAME_LEAD_NS;
		} else
			continue;
		if (when >= ps->t_stop)
			break;
		/* sleep until due: 1 ms steps, the last one exact */
		for (int64_t now = now_ns(); now < when && !stop_flag; now = now_ns()) {
			const int64_t d = when - now;
			struct timespec ts = {0, (long)(d > 1000000 ? 1000000 : d)};
			nanosleep(&ts, NULL);
		}
		const int64_t lag = now_ns() - when;
		if (lag > 5000000) {
			ps->late++;
			ps->late_max = lag > ps->late_max ? lag : ps->late_max;
		}
		const int64_t moved = ps->offset + __atomic_load_n(&g_phase, __ATOMIC_ACQUIRE);
		if (r.type == REC_WMR) {
			put_wmr(ps->shm, (const struct q1wmr_shm *)buf, moved, ps->unhide);
			ps->played++;
		} else {
			ps->played += put_frames(ps->ring, buf, r.len, moved);
		}
	}
	free(buf);
	if (f)
		fclose(f);
	return NULL;
}

/* what the last play did (the test reads it) */
static struct
{
	uint64_t states, framesets, late;
	int64_t offset;
} last_play;

static int play(const char *path, double from_s, double seconds, int unhide, int frames_on, const char *wmr_path,
		const char *ring_path, const char *live)
{
	live_path = live;
	FILE *f = fopen(path, "rb");
	struct wmrrec_file_header h;
	if (!f || fread(&h, sizeof(h), 1, f) != 1 || memcmp(h.magic, WMRREC_MAGIC, 8) || h.version != WMRREC_VERSION ||
	    h.slot_size != sizeof(struct q1cam_ring_slot) || h.wmr_size != sizeof(struct q1wmr_shm) ||
	    h.wmr_version != Q1WMR_SHM_VERSION) {
		fprintf(stderr, "wmrrec: %s: not a recording this build can play\n", path);
		if (f)
			fclose(f);
		return 1;
	}
	/* the first record at or after the start */
	const int64_t t_from = h.start_ns + (int64_t)(from_s * 1e9);
	struct wmrrec_record r = {0};
	long pos = ftell(f);
	int found = 0;
	while (fread(&r, sizeof(r), 1, f) == 1) {
		if (r.t_ns >= t_from) {
			found = 1;
			break;
		}
		if (fseek(f, r.len, SEEK_CUR) != 0)
			break;
		pos = ftell(f);
	}
	fclose(f);
	if (!found) {
		fprintf(stderr, "wmrrec: nothing after +%.1f s\n", from_s);
		return 1;
	}
	struct q1wmr_shm *shm = create_shared(wmr_path, sizeof(struct q1wmr_shm), 0666);
	const size_t slot_bytes = (size_t)Q1CAM_MAX_CAMS * 640 * 480;
	struct q1cam_ring_header *ring =
		frames_on ? create_shared(ring_path, sizeof(struct q1cam_ring_header) + Q1CAM_RING_SLOTS * slot_bytes, 0644)
			  : NULL;
	if (!shm || (frames_on && !ring)) {
		fprintf(stderr, "wmrrec: cannot create the shared files: %s\n", strerror(errno));
		return 1;
	}
	memset(shm, 0, sizeof(*shm));
	shm->version = Q1WMR_SHM_VERSION;
	shm->pid = (uint32_t)getpid();
	__atomic_store_n(&shm->magic, Q1WMR_SHM_MAGIC, __ATOMIC_RELEASE);
	if (ring) {
		ring->version = Q1CAM_RING_VERSION;
		ring->header_size = sizeof(*ring);
		ring->slot_count = Q1CAM_RING_SLOTS;
		ring->slot_bytes = (uint32_t)slot_bytes;
		ring->producer_pid = getpid();
		__atomic_store_n(&ring->magic, Q1CAM_RING_MAGIC, __ATOMIC_RELEASE);
	}
	struct sigaction sa = {0};
	sa.sa_handler = on_signal;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);

	/* the first recorded frame set's capture time, for the phase lock */
	int64_t first_capture = 0;
	if (ring) {
		FILE *g = fopen(path, "rb");
		struct wmrrec_record q;
		struct q1cam_ring_slot meta;
		if (g && fseek(g, pos, SEEK_SET) == 0)
			while (fread(&q, sizeof(q), 1, g) == 1) {
				if (q.type == REC_FRAMES && q.len >= sizeof(meta) && fread(&meta, sizeof(meta), 1, g) == 1) {
					first_capture = meta.capture_mono_ns;
					break;
				}
				if (fseek(g, q.len, SEEK_CUR) != 0)
					break;
			}
		if (g)
			fclose(g);
	}
	/* the first record 0.3 s from now, 1.5 s with the lock: its time to find the live frame sets */
	const int64_t offset = now_ns() + (live_path ? 1500000000ll : 300000000ll) - r.t_ns;
	int locked = 0;
	if (first_capture && live_path) {
		for (int i = 0; i < 12 && !stop_flag; i++) {
			int64_t e;
			live_ask();
			if (phase_error(first_capture, offset, &e)) {
				__atomic_store_n(&g_phase, e, __ATOMIC_RELEASE);
				locked = 1;
				break;
			}
			struct timespec ts = {0, 100000000};
			nanosleep(&ts, NULL);
		}
	}
	const int64_t t_stop = r.t_ns + offset + (int64_t)(seconds * 1e9);
	fprintf(stderr, "wmrrec: playing from +%.1f s, %.1f s, %s\n", (double)(r.t_ns - h.start_ns) / 1e9, seconds,
		locked ? "locked to the live frame sets" : "no live frame sets: not locked");
	struct play_stream ws = {path, pos, REC_WMR, offset, t_stop, shm, NULL, unhide, 0, 0, 0, 0};
	struct play_stream fs = {path, pos, REC_FRAMES, offset, t_stop, NULL, ring, unhide, locked, 0, 0, 0};
	pthread_t th;
	const int threaded = ring && pthread_create(&th, NULL, play_stream_run, &fs) == 0;
	play_stream_run(&ws);
	if (threaded)
		pthread_join(th, NULL);
	/* the controllers gone, as when q1wmrd stops */
	for (int k = 0; k < 2; k++) {
		struct q1wmr_controller *c = &shm->hand[k];
		__atomic_store_n(&c->seq, c->seq | 1, __ATOMIC_RELEASE);
		c->connected = 0;
		__atomic_store_n(&c->seq, (c->seq | 1) + 1, __ATOMIC_RELEASE);
	}
	last_play.states = ws.played;
	last_play.framesets = fs.played;
	last_play.late = ws.late + fs.late;
	last_play.offset = offset;
	fprintf(stderr, "wmrrec: played %llu states (%llu late by more than 5 ms, max %.1f ms), %llu frame sets (%llu late, "
		"max %.1f ms)%s\n",
		(unsigned long long)ws.played, (unsigned long long)ws.late, (double)ws.late_max / 1e6,
		(unsigned long long)fs.played, (unsigned long long)fs.late, (double)fs.late_max / 1e6,
		stop_flag ? ", signal" : "");
	if (locked)
		fprintf(stderr, "wmrrec: phase %+.2f ms at the end\n", (double)__atomic_load_n(&g_phase, __ATOMIC_ACQUIRE) / 1e6);
	return 0;
}

/* what a recording holds */
struct wmrrec_stats
{
	int truncated;
	double length_s, frames_span_s, longest_gap_ms;
	uint64_t frames, frameset_gaps, images, raw_bytes, stored_bytes;
	uint64_t wmr_states, samples[2], samples_lost[2], connected[2];
	uint64_t poses, head_valid, pos_tracked[2];
};
static int scan(const char *path, struct wmrrec_stats *st)
{
	memset(st, 0, sizeof(*st));
	FILE *f = fopen(path, "rb");
	if (!f) {
		fprintf(stderr, "wmrrec: %s: %s\n", path, strerror(errno));
		return 1;
	}
	struct wmrrec_file_header h;
	if (fread(&h, sizeof(h), 1, f) != 1 || memcmp(h.magic, WMRREC_MAGIC, 8) || h.version != WMRREC_VERSION ||
	    h.slot_size != sizeof(struct q1cam_ring_slot) || h.wmr_size != sizeof(struct q1wmr_shm) ||
	    h.track_size != sizeof(struct q1track_shm)) {
		fprintf(stderr, "wmrrec: %s: not a recording of this version\n", path);
		fclose(f);
		return 1;
	}
	uint32_t last_count[2] = {0, 0};
	int have_count[2] = {0, 0};
	uint64_t last_fs = 0;
	int64_t first_cap = 0, last_cap = 0, dt_max = 0, t_last = h.start_ns;
	struct wmrrec_record r;
	static uint8_t buf[8 << 20];
	while (fread(&r, sizeof(r), 1, f) == 1) {
		if (r.len > sizeof(buf) || fread(buf, 1, r.len, f) != r.len) {
			st->truncated = 1;
			break;
		}
		t_last = r.t_ns;
		if (r.type == REC_NOTE) {
			printf("note +%.3f s: %.*s\n", (double)(r.t_ns - h.start_ns) / 1e9, (int)r.len, (const char *)buf);
		} else if (r.type == REC_FRAMES && r.len >= sizeof(struct q1cam_ring_slot)) {
			const struct q1cam_ring_slot *s = (const void *)buf;
			if (st->frames && s->frameset != last_fs + 1)
				st->frameset_gaps += s->frameset > last_fs ? s->frameset - last_fs - 1 : 1;
			if (st->frames && s->capture_mono_ns - last_cap > dt_max)
				dt_max = s->capture_mono_ns - last_cap;
			if (!st->frames)
				first_cap = s->capture_mono_ns;
			last_fs = s->frameset;
			last_cap = s->capture_mono_ns;
			size_t o = sizeof(*s);
			for (uint32_t i = 0; i < s->ncams && i < Q1CAM_MAX_CAMS; i++) {
				if (!s->cam[i].present)
					continue;
				const struct wmrrec_pixels *p = (const void *)(buf + o);
				if (o + sizeof(*p) > r.len || o + sizeof(*p) + p->data_len > r.len) {
					st->truncated = 1;
					break;
				}
				st->images++;
				st->raw_bytes += p->raw_len;
				st->stored_bytes += p->data_len;
				o += sizeof(*p) + p->data_len;
			}
			st->frames++;
		} else if (r.type == REC_WMR && r.len == sizeof(struct q1wmr_shm)) {
			const struct q1wmr_shm *s = (const void *)buf;
			for (int k = 0; k < 2; k++) {
				const uint32_t c = s->hand[k].imu_count;
				if (have_count[k] && c != last_count[k]) {
					const uint32_t d = c - last_count[k];
					st->samples[k] += d;
					if (d > Q1WMR_IMU_RING)
						st->samples_lost[k] += d - Q1WMR_IMU_RING;
				}
				last_count[k] = c;
				have_count[k] = 1;
				st->connected[k] += s->hand[k].connected != 0;
			}
			st->wmr_states++;
		} else if (r.type == REC_TRACK && r.len == sizeof(struct q1track_shm)) {
			const struct q1track_shm *s = (const void *)buf;
			st->head_valid += s->head.valid && (s->head.status & Q1TRACK_POS_VALID);
			for (int k = 0; k < 2; k++)
				st->pos_tracked[k] +=
					s->controller[k].connected && (s->controller[k].pose.status & Q1TRACK_POS_TRACKED);
			st->poses++;
		}
	}
	fclose(f);
	st->length_s = (double)(t_last - h.start_ns) / 1e9;
	st->frames_span_s = (double)(last_cap - first_cap) / 1e9;
	st->longest_gap_ms = (double)dt_max / 1e6;
	return 0;
}

static int __attribute__((unused)) info(const char *path)
{
	struct wmrrec_stats st;
	if (scan(path, &st))
		return 1;
	printf("length %.1f s%s\n", st.length_s, st.truncated ? " (truncated)" : "");
	printf("frame sets %llu over %.1f s, %llu missing by their counter, longest gap %.1f ms; %llu images, %.1f MB raw, "
	       "%.1f MB stored\n",
	       (unsigned long long)st.frames, st.frames_span_s, (unsigned long long)st.frameset_gaps, st.longest_gap_ms,
	       (unsigned long long)st.images, (double)st.raw_bytes / 1e6, (double)st.stored_bytes / 1e6);
	for (int k = 0; k < 2; k++)
		printf("%s WMR: connected in %llu of %llu states, %llu IMU samples, %llu lost between states\n",
		       k ? "right" : "left", (unsigned long long)st.connected[k], (unsigned long long)st.wmr_states,
		       (unsigned long long)st.samples[k], (unsigned long long)st.samples_lost[k]);
	printf("poses %llu: head valid %llu, left tracked %llu, right tracked %llu\n", (unsigned long long)st.poses,
	       (unsigned long long)st.head_valid, (unsigned long long)st.pos_tracked[0], (unsigned long long)st.pos_tracked[1]);
	return st.truncated;
}

#ifndef WMRREC_NO_MAIN
int main(int argc, char **argv)
{
	if (argc >= 4 && !strcmp(argv[1], "record")) {
		const char *ring = Q1CAM_CTL_RING_PATH, *wmr = Q1WMR_SHM_PATH, *track = Q1TRACK_SHM_PATH;
		for (int i = 4; i + 1 < argc; i += 2) {
			if (!strcmp(argv[i], "--ring"))
				ring = argv[i + 1];
			else if (!strcmp(argv[i], "--wmr"))
				wmr = argv[i + 1];
			else if (!strcmp(argv[i], "--track"))
				track = argv[i + 1];
		}
		return record(argv[2], atof(argv[3]), ring, wmr, track, WMRREC_MIN_FREE);
	}
	if (argc == 3 && !strcmp(argv[1], "info"))
		return info(argv[2]);
	if (argc >= 3 && !strcmp(argv[1], "play")) {
		double from = 0, seconds = WMRREC_MAX_SECONDS;
		int unhide = 0, frames = 1;
		const char *wmr = Q1WMR_SHM_PATH, *ring = WMRREC_REPLAY_RING, *live = Q1CAM_CTL_RING_PATH;
		for (int i = 3; i < argc; i++) {
			if (!strcmp(argv[i], "--from") && i + 1 < argc)
				from = atof(argv[++i]);
			else if (!strcmp(argv[i], "--seconds") && i + 1 < argc)
				seconds = atof(argv[++i]);
			else if (!strcmp(argv[i], "--unhide"))
				unhide = 1;
			else if (!strcmp(argv[i], "--no-frames"))
				frames = 0;
			else if (!strcmp(argv[i], "--wmr") && i + 1 < argc)
				wmr = argv[++i];
			else if (!strcmp(argv[i], "--ring") && i + 1 < argc)
				ring = argv[++i];
			else if (!strcmp(argv[i], "--no-lock"))
				live = NULL;
		}
		return play(argv[2], from, seconds, unhide, frames, wmr, ring, live);
	}
	fprintf(stderr, "usage: wmrrec record OUT SECONDS [--ring P] [--wmr P] [--track P] | wmrrec info FILE |\n"
			"       wmrrec play FILE [--from S] [--seconds S] [--unhide] [--no-frames] [--no-lock] [--wmr P]\n");
	return 2;
}
#endif
