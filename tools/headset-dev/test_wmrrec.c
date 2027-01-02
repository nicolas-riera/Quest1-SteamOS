// SPDX-License-Identifier: MIT
/*
 * wmrrec (tools/headset-dev/wmrrec.c) against simulated producers: camtap's CONTROLLER ring at 30 frame sets a second,
 * q1wmrd's shared memory with one controller's IMU samples, q1trackd's poses. A recording of 1 s must hold every frame
 * set in order, each camera's pixels exactly, every IMU sample, and the poses. Built without zstd here (frames stored
 * raw); on the headset also with -DWMRREC_ZSTD -lzstd, the compressed path.
 */
#define WMRREC_NO_MAIN
#include "wmrrec.c"

#include <pthread.h>

static int failures;
#define CHECK(c, ...) \
	do { \
		if (!(c)) { \
			failures++; \
			fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
			fprintf(stderr, __VA_ARGS__); \
			fputc('\n', stderr); \
		} \
	} while (0)

#define W 640
#define H 480
#define FIRST_FS 100

static uint8_t pattern(uint64_t fs, uint32_t cam, uint32_t x, uint32_t y)
{
	return (uint8_t)(fs * 7 + cam * 31 + x + y * 3);
}

static void *map_rw(const char *path, size_t size)
{
	int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
	if (fd < 0 || ftruncate(fd, (off_t)size) != 0)
		return NULL;
	void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	return p == MAP_FAILED ? NULL : p;
}

struct producers
{
	struct q1cam_ring_header *ring;
	struct q1wmr_shm *wmr;
	struct q1track_shm *track;
	double seconds;
	uint32_t written;
};

static void *produce(void *arg)
{
	struct producers *p = arg;
	const int64_t t0 = now_ns();
	int64_t next_frame = t0;
	uint64_t fs = FIRST_FS;
	while (now_ns() - t0 < (int64_t)(p->seconds * 1e9)) {
		const int64_t t = now_ns();
		if (t >= next_frame) {
			const uint32_t wc = p->ring->write_count;
			struct q1cam_ring_slot *s = &p->ring->slot[wc % Q1CAM_RING_SLOTS];
			uint8_t *area = (uint8_t *)p->ring + p->ring->header_size + (size_t)(wc % Q1CAM_RING_SLOTS) * p->ring->slot_bytes;
			__atomic_add_fetch(&s->seq, 1, __ATOMIC_RELEASE);
			s->frame_type = Q1CAM_FRAME_CONTROLLER;
			s->frameset = fs;
			s->capture_mono_ns = t - 6000000;
			s->arrival_mono_ns = t;
			s->ncams = Q1CAM_MAX_CAMS;
			for (uint32_t i = 0; i < Q1CAM_MAX_CAMS; i++) {
				s->cam[i] = (struct q1cam_ring_cam){1, i, W, H, W, i * W * H, 0.0004f, 4.0f};
				for (uint32_t y = 0; y < H; y++)
					for (uint32_t x = 0; x < W; x++)
						area[i * W * H + y * W + x] = pattern(fs, i, x, y);
			}
			__atomic_add_fetch(&s->seq, 1, __ATOMIC_RELEASE);
			__atomic_add_fetch(&p->ring->write_count, 1, __ATOMIC_RELEASE);
			p->written++;
			fs++;
			next_frame += 33333333;
			/* the left controller: 4 IMU samples a frame set, ~120 a second */
			struct q1wmr_controller *c = &p->wmr->hand[0];
			__atomic_add_fetch(&c->seq, 1, __ATOMIC_RELEASE);
			c->connected = 1;
			for (int k = 0; k < 4; k++) {
				c->imu[c->imu_count % Q1WMR_IMU_RING].time_ns = t - 12000000 + k * 8000000;
				c->imu_count++;
			}
			__atomic_add_fetch(&c->seq, 1, __ATOMIC_RELEASE);
		}
		__atomic_add_fetch(&p->track->seq, 1, __ATOMIC_RELEASE);
		p->track->head.valid = 1;
		p->track->head.status = Q1TRACK_POS_VALID | Q1TRACK_POS_TRACKED;
		p->track->updates++;
		__atomic_add_fetch(&p->track->seq, 1, __ATOMIC_RELEASE);
		usleep(2000);
	}
	return NULL;
}

int main(void)
{
	char dir[] = "/tmp/test_wmrrec_XXXXXX";
	if (!mkdtemp(dir)) {
		perror("mkdtemp");
		return 1;
	}
	char ring_path[256], wmr_path[256], track_path[256], out[256];
	snprintf(ring_path, sizeof(ring_path), "%s/ctlcams", dir);
	snprintf(wmr_path, sizeof(wmr_path), "%s/wmr", dir);
	snprintf(track_path, sizeof(track_path), "%s/poses", dir);
	snprintf(out, sizeof(out), "%s/rec", dir);

	const size_t slot_bytes = (size_t)Q1CAM_MAX_CAMS * W * H;
	const size_t ring_size = sizeof(struct q1cam_ring_header) + Q1CAM_RING_SLOTS * slot_bytes;
	struct producers p = {.seconds = 1.6};
	p.ring = map_rw(ring_path, ring_size);
	p.wmr = map_rw(wmr_path, sizeof(struct q1wmr_shm));
	p.track = map_rw(track_path, sizeof(struct q1track_shm));
	if (!p.ring || !p.wmr || !p.track) {
		perror("map");
		return 1;
	}
	p.ring->version = Q1CAM_RING_VERSION;
	p.ring->header_size = sizeof(struct q1cam_ring_header);
	p.ring->slot_count = Q1CAM_RING_SLOTS;
	p.ring->slot_bytes = (uint32_t)slot_bytes;
	p.ring->magic = Q1CAM_RING_MAGIC;
	p.wmr->version = Q1WMR_SHM_VERSION;
	p.wmr->magic = Q1WMR_SHM_MAGIC;
	p.track->version = Q1TRACK_VERSION;
	p.track->magic = Q1TRACK_MAGIC;

	pthread_t th;
	pthread_create(&th, NULL, produce, &p);
	usleep(200000);
	const int rc = record(out, 1.0, ring_path, wmr_path, track_path, 0);
	pthread_join(th, NULL);
	CHECK(rc == 0, "record returned %d", rc);

	struct wmrrec_stats st;
	CHECK(scan(out, &st) == 0, "scan");
	CHECK(!st.truncated, "truncated");
	CHECK(st.frames >= 26 && st.frames <= 32, "%llu frame sets in 1 s", (unsigned long long)st.frames);
	// (those that this PC did not run in time: a shared macOS runner stopped it for 33 ms, 2026-12-24, and twice, 2026-12-30)
	CHECK(st.frameset_gaps <= 3, "%llu frame sets missing", (unsigned long long)st.frameset_gaps);
	CHECK(st.images == st.frames * Q1CAM_MAX_CAMS, "%llu images", (unsigned long long)st.images);
	CHECK(st.raw_bytes == st.images * W * H && st.stored_bytes <= st.raw_bytes, "sizes");
	CHECK(st.samples[0] >= (st.frames - 1) * 4 && st.samples_lost[0] == 0, "left samples %llu, lost %llu",
	      (unsigned long long)st.samples[0], (unsigned long long)st.samples_lost[0]);
	CHECK(st.samples[1] == 0 && st.connected[1] == 0, "right controller");
	CHECK(st.connected[0] > 0, "left connected");
	/* q1trackd's poses come every 2 ms here and are kept 5 ms apart: ~150 in 1 s. How many is the machine's: a macOS runner whose
	 * sleeps overshot gave 37 beside all of the 29 frame sets (2026-12-30), so they are counted against those, not against the clock */
	CHECK(st.poses >= st.frames && st.head_valid == st.poses, "poses %llu, head valid %llu", (unsigned long long)st.poses,
	      (unsigned long long)st.head_valid);

	/* every image as written */
	FILE *f = fopen(out, "rb");
	struct wmrrec_file_header fh;
	CHECK(f && fread(&fh, sizeof(fh), 1, f) == 1, "header");
	struct wmrrec_record r;
	static uint8_t buf[8 << 20];
	uint64_t checked = 0, wrong = 0;
	while (f && fread(&r, sizeof(r), 1, f) == 1 && r.len <= sizeof(buf) && fread(buf, 1, r.len, f) == r.len) {
		if (r.type != REC_FRAMES)
			continue;
		const struct q1cam_ring_slot *s = (const void *)buf;
		size_t o = sizeof(*s);
		for (uint32_t i = 0; i < s->ncams; i++) {
			const struct wmrrec_pixels *px = (const void *)(buf + o);
			const uint8_t *d = buf + o + sizeof(*px);
			CHECK(px->raw_len == W * H, "pixels header");
#ifdef WMRREC_ZSTD
			static uint8_t unpacked[W * H];
			if (px->method == PIX_ZSTD) {
				CHECK(ZSTD_decompress(unpacked, sizeof(unpacked), d, px->data_len) == W * H, "zstd");
				d = unpacked;
			}
#endif
			CHECK(px->method == PIX_RAW || px->method == PIX_ZSTD, "method %u", px->method);
			for (uint32_t y = 0; y < H; y += 7)
				for (uint32_t x = 0; x < W; x += 5)
					wrong += d[y * W + x] != pattern(s->frameset, s->cam[i].cam_id, x, y);
			o += sizeof(*px) + px->data_len;
		}
		checked++;
	}
	if (f)
		fclose(f);
	CHECK(checked == st.frames && wrong == 0, "%llu frame sets checked, %llu wrong pixels", (unsigned long long)checked,
	      (unsigned long long)wrong);

	/* the recording played back: every state and frame set, the pictures as recorded, and the frames and the IMU moved
	 * by the same offset (their timing against each other is what Meta's tracker reacts to) */
	char play_wmr[256], play_ring[256];
	snprintf(play_wmr, sizeof(play_wmr), "%s/play-wmr", dir);
	snprintf(play_ring, sizeof(play_ring), "%s/play-ring", dir);
	CHECK(play(out, 0, 30, 1, 1, play_wmr, play_ring, NULL) == 0, "play");
	CHECK(last_play.framesets == st.frames, "%llu of %llu frame sets played", (unsigned long long)last_play.framesets,
	      (unsigned long long)st.frames);
	CHECK(last_play.states == st.wmr_states, "%llu of %llu states played", (unsigned long long)last_play.states,
	      (unsigned long long)st.wmr_states);
	/* lateness is the machine's: reported, not checked (a CI runner's sleeps overshoot by tens of ms) */
	if (last_play.late)
		printf("test_wmrrec: %llu records played more than 5 ms late\n", (unsigned long long)last_play.late);
	size_t psz = 0, wsz = 0;
	const struct q1cam_ring_header *pr = map_ro(play_ring, &psz);
	const struct q1wmr_shm *pw = map_ro(play_wmr, &wsz);
	CHECK(pr && pw && pr->magic == Q1CAM_RING_MAGIC && pw->magic == Q1WMR_SHM_MAGIC, "played files");
	if (pr && pw) {
		const struct q1cam_ring_slot *ls = &pr->slot[(pr->write_count - 1) % pr->slot_count];
		const uint64_t fs = ls->frameset;
		const int64_t rec_capture = ls->capture_mono_ns - last_play.offset;
		const uint8_t *a = (const uint8_t *)pr + pr->header_size + (size_t)((pr->write_count - 1) % pr->slot_count) * pr->slot_bytes;
		uint64_t bad = 0;
		for (uint32_t i = 0; i < ls->ncams; i++)
			for (uint32_t y = 0; y < H; y += 11)
				for (uint32_t x = 0; x < W; x += 13)
					bad += a[ls->cam[i].offset + y * W + x] != pattern(fs, ls->cam[i].cam_id, x, y);
		CHECK(ls->ncams == Q1CAM_MAX_CAMS && bad == 0, "last played frame set: %u cameras, %llu wrong pixels", ls->ncams,
		      (unsigned long long)bad);
		/* the producer dated the frame set's capture 6 ms before its IMU samples' first: still so after the move */
		CHECK(rec_capture > 0 && fs >= FIRST_FS, "capture moved back %lld", (long long)rec_capture);
		const struct q1wmr_controller *c = &pw->hand[0];
		CHECK(c->connected == 0, "left released at the end");
		const int64_t newest = c->imu[(c->imu_count - 1) % Q1WMR_IMU_RING].time_ns - last_play.offset;
		CHECK(newest > 0 && newest - rec_capture > -200000000 && newest - rec_capture < 200000000,
		      "IMU and pictures moved together (%.1f ms apart)", (double)(newest - rec_capture) / 1e6);
		CHECK(c->touch_off == 0, "unhidden");
	}
	unlink(play_wmr);
	unlink(play_ring);

	unlink(ring_path);
	unlink(wmr_path);
	unlink(track_path);
	unlink(out);
	rmdir(dir);
	if (failures)
		return 1;
	printf("test_wmrrec: ok (%llu frame sets, %llu samples, %llu poses)\n", (unsigned long long)st.frames,
	       (unsigned long long)st.samples[0], (unsigned long long)st.poses);
	return 0;
}
