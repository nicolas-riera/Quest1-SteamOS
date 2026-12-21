// q1splash: the boot animation, drawn straight on the Quest 1 panels like the Steam Frame does (no
// tracking, no compositor): reads raw RGBA frames from stdin (q1splash-play decodes Steam's own
// steamframe_startup_450x450.webm with GStreamer, paced to its clock) and shows each one centered
// around each lens axis, on a black background. Panels as src/q1black: gralloc buffers committed with
// MSMFB_ATOMIC_COMMIT on the DMA pipes 64/128, one per panel. The framebuffer is seen rotated by
// 180 degrees and its left half is the right eye; each half gets the image rotated, so it stays
// upright. Two buffers: a buffer is written again only after the next commit,
// which releases it. At the end of the stream the last frame (the Steam logo) stays on the panels until
// SteamVR shows something. The cached logo or first movie frame publishes /run/quest1-splash-hold under an exclusive
// lock and releases Monado to initialize. Only the end of playback releases the lock for takeover at
// SteamVR's first frame by unlinking that file under its flock. Until then, while the headset is not worn,
// Monado creates /run/quest1-splash-off and q1splash powers the panels down; when the file goes, it lights them
// again with the last frame. If nobody has taken them after Q1SPLASH_HOLD_S seconds (60), or on SIGTERM,
// q1splash blanks and powers the panels down itself.
// Before the decoder's first frame it shows the movie's first frame kept from the last boot (/var/cache/q1splash/
// first.rgba, written here), which q1logo (q1logo.c) has shown since early in the boot: no black in between. Its
// first commit creates /run/quest1-splash-lit, and q1logo lets go of the panels (2026-12-05).
// Build (in Holo; msm_mdp_ext.h from the kernel uapi, as for src/q1black):
//   gcc -O2 -Wall -o q1splash q1splash.c -Iinc -I/opt/hybris/include -L/opt/hybris/lib
//       -Wl,-rpath,/opt/hybris/lib -lhybris-common
// Run: ... | LD_PRELOAD=/opt/hybris/lib/libbionictls.so q1splash <width> <height>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#ifndef __user
#define __user // kernel uapi annotation
#endif
#include <linux/msm_mdp_ext.h>

#include "q1splash_rate.h"

extern void *android_dlopen(const char *filename, int flag);
extern void *android_dlsym(void *handle, const char *symbol);

typedef struct {
	uint32_t width, height, layers, format;
	uint64_t usage;
	uint32_t stride, rfu0;
	uint64_t rfu1;
} ahb_desc;

typedef struct {
	int version, numFds, numInts;
	int data[];
} native_handle;

#define AHB_FORMAT_R8G8B8A8_UNORM 1
#define AHB_USAGE_CPU_WRITE_OFTEN (3ULL << 4)
#define AHB_USAGE_COMPOSER_OVERLAY (1ULL << 11)

#define PANEL_W 1440
#define PANEL_H 1600

// Where the frame sits in each half of the buffer (the buffer seen turned by 180 degrees). Height: the lens axis, as
// Monado's warp has it (comp_window_mdp.c: lens centre 2.72 mm up from the panel centre, 41.25 um pixels). Across:
// 123 px towards the nose from each half's centre, so that the boot logo stays at the depth of the logo the bootloader
// draws before it. Until 2026-12-21 it was the lens axis (2.986 mm, 72 px): the picture sat at infinity and moved back
// when the bootloader's frame was replaced (user: "it recedes much further"). The Oculus logo in the splash partition's
// 2880x1600 frame is 132 px towards the nose; the Meta logo the bootloader shows is not in any dump, so the value was
// set by eye, one boot each (2026-12-21): 132 a little closer, 120 farther, 126 and 124 slightly closer, 122 farther, 123
// "maybe a very slight move".
#define EYE_X 123
static const int lens_x[2] = {PANEL_W / 2 + EYE_X, PANEL_W / 2 - EYE_X}, lens_y = PANEL_H / 2 + 66;

#define HOLD_FILE "/run/quest1-splash-hold"
#define OFF_FILE "/run/quest1-splash-off"

static volatile sig_atomic_t stop;
static void on_signal(int s) { stop = 1; }

static int (*ahb_lock)(void *, uint64_t, int32_t, const void *, void **);
static int (*ahb_unlock)(void *, int32_t *);

struct buffer {
	void *ahb;
	ahb_desc d;
	int fd;
	uint32_t flags;
};

static int alloc_buffer(int (*allocate)(const ahb_desc *, void **), void (*describe)(const void *, ahb_desc *),
                        const native_handle *(*get_handle)(const void *), struct buffer *b)
{
	b->d = (ahb_desc){.width = 2 * PANEL_W, .height = PANEL_H, .layers = 1, .format = AHB_FORMAT_R8G8B8A8_UNORM,
	                  .usage = AHB_USAGE_CPU_WRITE_OFTEN | AHB_USAGE_COMPOSER_OVERLAY};
	if (allocate(&b->d, &b->ahb))
		return -1;
	describe(b->ahb, &b->d);
	const native_handle *nh = get_handle(b->ahb);
	b->fd = nh->data[0];
	b->flags = (uint32_t)nh->data[3];
	return 0;
}

// no frame: all black; else the frame (w x h RGBA) rotated by 180 degrees around each lens axis
// (the rest of the buffer stays black from the first call)
static int draw(struct buffer *b, const uint8_t *frame, int w, int h)
{
	uint32_t *px = NULL;
	if (ahb_lock(b->ahb, AHB_USAGE_CPU_WRITE_OFTEN, -1, NULL, (void **)&px))
		return -1;
	const uint32_t stride = b->d.stride;
	if (!frame)
		for (uint32_t y = 0; y < PANEL_H; y++)
			for (uint32_t x = 0; x < 2 * PANEL_W; x++)
				px[(size_t)y * stride + x] = 0xff000000;
	else {
		const uint32_t *src = (const uint32_t *)frame;
		const int y0 = lens_y - h / 2;
		for (int half = 0; half < 2; half++)
			for (int y = 0; y < h; y++) {
				uint32_t *dst = px + (size_t)(y0 + h - 1 - y) * stride + half * PANEL_W + lens_x[half] - w / 2 + w - 1;
				const uint32_t *s = src + (size_t)y * w;
				for (int x = 0; x < w; x++)
					dst[-x] = s[x] | 0xff000000;
			}
	}
	ahb_unlock(b->ahb, NULL);
	return 0;
}

static int commit(int fb, const struct buffer *b)
{
	struct mdp_input_layer layers[2];
	memset(layers, 0, sizeof(layers));
	const uint32_t pipes[2] = {64, 128}; // DMA0, DMA1: one per panel, as Monado
	for (int i = 0; i < 2; i++) {
		struct mdp_input_layer *l = &layers[i];
		l->pipe_ndx = pipes[i];
		l->alpha = 0xff;
		l->blend_op = BLEND_OP_OPAQUE;
		l->color_space = MDP_CSC_ITU_R_709;
		l->src_rect = (struct mdp_rect){i * PANEL_W, 0, PANEL_W, PANEL_H};
		l->dst_rect = (struct mdp_rect){i * PANEL_W, 0, PANEL_W, PANEL_H};
		l->buffer.width = b->d.stride;
		l->buffer.height = b->d.height;
		l->buffer.format = (b->flags & 0x08000000) ? MDP_RGBA_8888_UBWC : MDP_RGBA_8888;
		l->buffer.planes[0].fd = b->fd;
		l->buffer.planes[0].stride = b->d.stride * 4;
		l->buffer.plane_count = 1;
		l->buffer.fence = -1;
	}
	struct mdp_layer_commit c;
	memset(&c, 0, sizeof(c));
	c.version = MDP_COMMIT_VERSION_1_0;
	c.commit_v1.input_layers = layers;
	c.commit_v1.input_layer_cnt = 2;
	c.commit_v1.release_fence = -1;
	c.commit_v1.retire_fence = -1;
	if (ioctl(fb, MSMFB_ATOMIC_COMMIT, &c) < 0) {
		fprintf(stderr, "q1splash: MSMFB_ATOMIC_COMMIT: %s (layer errors %d %d)\n", strerror(errno),
		        layers[0].error_code, layers[1].error_code);
		return -1;
	}
	if (c.commit_v1.retire_fence >= 0)
		close(c.commit_v1.retire_fence);
	if (c.commit_v1.release_fence >= 0)
		close(c.commit_v1.release_fence);
	return 0;
}

// sd_notify("READY=1") without libsystemd
static void notify_ready(void)
{
	const char *path = getenv("NOTIFY_SOCKET");
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	if (!path || (path[0] != '/' && path[0] != '@') || strlen(path) >= sizeof(a.sun_path))
		return;
	strcpy(a.sun_path, path);
	if (a.sun_path[0] == '@')
		a.sun_path[0] = 0;
	int s = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (s < 0)
		return;
	sendto(s, "READY=1", 7, 0, (struct sockaddr *)&a, offsetof(struct sockaddr_un, sun_path) + strlen(path));
	close(s);
}

// Publish READY only with the hold locked. Monado can start during audio
// preroll, but its first commit must wait for playback or failure cleanup.
static int begin_handoff(void)
{
	int lock_fd = open(HOLD_FILE, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	if (lock_fd < 0 || flock(lock_fd, LOCK_EX) < 0) {
		perror("q1splash: lock " HOLD_FILE);
		if (lock_fd >= 0)
			close(lock_fd);
		return -1;
	}
	unlink(OFF_FILE);
	notify_ready();
	return lock_fd;
}

// The last frame (in @p last) stays lit for Monado (HOLD_FILE); the panels are off while OFF_FILE exists (headset
// not worn). True if Monado took the panels over; false if the hold ended (timeout, SIGTERM) with the panels
// still ours: the caller blanks them, with the lock held (@p lit: they are still on).
static bool hold_last_frame(int fb, const struct buffer *last, int lock_fd, bool *lit_out)
{
	*lit_out = true;
	// Monado's take_splash_locked waits on this same inode before its first commit.
	if (flock(lock_fd, LOCK_UN) < 0)
		return false;
	const char *e = getenv("Q1SPLASH_HOLD_S");
	int left_ms = (e ? atoi(e) : 60) * 1000;
	bool lit = true;
	struct stat st;
	while (!stop && left_ms > 0 && fstat(lock_fd, &st) == 0 && st.st_nlink > 0) {
		bool off = access(OFF_FILE, F_OK) == 0;
		// under the lock, and only while the panels are still ours: Monado takes them over with it held
		if (off == lit && flock(lock_fd, LOCK_EX) == 0) {
			if (fstat(lock_fd, &st) == 0 && st.st_nlink > 0) {
				// off as Monado does it (HSYNC_SUSPEND keeps the fan running); on: the panels lose the frame
				if (ioctl(fb, FBIOBLANK, off ? FB_BLANK_HSYNC_SUSPEND : FB_BLANK_UNBLANK) < 0)
					perror("q1splash: FBIOBLANK");
				if (!off && commit(fb, last) < 0)
					fprintf(stderr, "q1splash: the last frame could not be shown again\n");
				lit = *lit_out = !off;
				printf("q1splash: headset %s, panels %s\n", off ? "removed" : "worn", off ? "off" : "on");
			}
			flock(lock_fd, LOCK_UN);
		}
		usleep(100000);
		left_ms -= 100;
	}
	while (flock(lock_fd, LOCK_EX) < 0 && errno == EINTR)
		;
	// still ours if it is still linked: the caller unlinks it once the panels are off, so Monado (waiting on
	// the lock, or seeing the file) never commits while they power down
	return fstat(lock_fd, &st) == 0 && st.st_nlink == 0;
}

static size_t read_full(int fd, uint8_t *p, size_t n)
{
	size_t got = 0;
	while (got < n && !stop) {
		ssize_t r = read(fd, p + got, n - got);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		got += (size_t)r;
	}
	return got;
}

// The movie's first frame (raw RGBA), for q1logo (src/q1splash/q1logo.c) early in the next boot and for this before
// the decoder's first frame. Made from the movie on the headset: nothing of Valve's is shipped.
#define CACHE_FILE "/var/cache/q1splash/first.rgba"
//! Made once q1splash has committed on the panels (q1logo then lets go of them).
#define LIT_FILE "/run/quest1-splash-lit"

static bool read_cache(uint8_t *buf, size_t size)
{
	int fd = open(CACHE_FILE, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	bool ok = read_full(fd, buf, size) == size;
	char extra;
	ok = ok && read(fd, &extra, 1) == 0; // exactly one frame of this size
	close(fd);
	return ok;
}

static void write_cache(const uint8_t *buf, size_t size)
{
	int fd = open(CACHE_FILE ".tmp", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0)
		return;
	bool ok = write(fd, buf, size) == (ssize_t)size && fsync(fd) == 0;
	close(fd);
	if (ok && rename(CACHE_FILE ".tmp", CACHE_FILE) == 0)
		printf("q1splash: first frame kept for the next boot's logo\n");
	else
		unlink(CACHE_FILE ".tmp");
}

// The panels at the movie's rate while it plays (q1splash_rate.h), and back to theirs after it, before Monado may
// commit: it waits for the hold lock, which hold_last_frame releases only once the movie is over.
#define FB_SYSFS "/sys/class/graphics/fb0/"
#define MOVIE_HZ 60
static int rate_before; //!< the panels' rate before the movie, to put back; 0: not changed

static int read_sysfs(const char *path, char *buf, size_t n)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	ssize_t r = read(fd, buf, n - 1);
	close(fd);
	if (r < 0)
		return -1;
	buf[r] = 0;
	return 0;
}

static int write_rate(int hz)
{
	int fd = open(FB_SYSFS "dynamic_fps", O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	char v[16];
	int n = snprintf(v, sizeof(v), "%d", hz);
	int r = write(fd, v, (size_t)n) == n ? 0 : -1;
	close(fd);
	return r;
}

static void movie_rate_begin(void)
{
	char info[4096], cur[32];
	if (read_sysfs(FB_SYSFS "msm_fb_panel_info", info, sizeof(info)) < 0 ||
	    read_sysfs(FB_SYSFS "dynamic_fps", cur, sizeof(cur)) < 0)
		return;
	int want = panel_rate_for_movie(panel_rates_parse(info), MOVIE_HZ), was = atoi(cur);
	if (want == 0 || was <= 0 || was == want)
		return;
	if (write_rate(want) < 0) {
		perror("q1splash: " FB_SYSFS "dynamic_fps");
		return;
	}
	rate_before = was;
	printf("q1splash: panels at %d Hz for the movie (were %d Hz)\n", want, was);
}

static void movie_rate_end(void)
{
	if (rate_before == 0)
		return;
	if (write_rate(rate_before) < 0)
		perror("q1splash: " FB_SYSFS "dynamic_fps back");
	else
		printf("q1splash: panels back at %d Hz\n", rate_before);
	rate_before = 0;
}

static void mark_lit(void)
{
	int fd = open(LIT_FILE, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	if (fd >= 0)
		close(fd);
}

int main(int argc, char **argv)
{
	int w = argc > 1 ? atoi(argv[1]) : 450, h = argc > 2 ? atoi(argv[2]) : 450;
	if (w <= 0 || h <= 0 || w > 2 * (PANEL_W / 2 - EYE_X) || h > PANEL_H - 2 * 66) {
		fprintf(stderr, "usage: %s <width> <height> < rgba-frames\n", argv[0]);
		return 2;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);

	void *lib = android_dlopen("libnativewindow.so", RTLD_NOW);
	if (!lib) {
		fprintf(stderr, "q1splash: cannot load libnativewindow.so\n");
		return 1;
	}
	int (*allocate)(const ahb_desc *, void **) = android_dlsym(lib, "AHardwareBuffer_allocate");
	void (*describe)(const void *, ahb_desc *) = android_dlsym(lib, "AHardwareBuffer_describe");
	const native_handle *(*get_handle)(const void *) = android_dlsym(lib, "AHardwareBuffer_getNativeHandle");
	ahb_lock = android_dlsym(lib, "AHardwareBuffer_lock");
	ahb_unlock = android_dlsym(lib, "AHardwareBuffer_unlock");

	struct buffer bufs[2];
	for (int i = 0; i < 2; i++)
		if (alloc_buffer(allocate, describe, get_handle, &bufs[i]) || draw(&bufs[i], NULL, 0, 0)) {
			fprintf(stderr, "q1splash: cannot allocate the panel buffers\n");
			return 1;
		}

	int fb = open("/dev/fb0", O_RDWR | O_CLOEXEC);
	if (fb < 0) {
		perror("q1splash: /dev/fb0");
		return 1;
	}
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	if (ioctl(fb, FBIOBLANK, FB_BLANK_UNBLANK) < 0)
		perror("q1splash: FBIOBLANK unblank");
	int lock_fd = -1;
	int frames = 0, fails = 0, cur = 0;
	// Frames shown late: more than two movie frames (60/s) after the one before, the stutter seen worn when the rest of
	// the boot (Monado, Steam, SteamVR) starts during the movie (2026-12-21).
	int late = 0;
	int max_at = 0;
	double last_t = 0, max_gap = 0;
	const size_t size = (size_t)w * h * 4;
	uint8_t *frame = malloc(size), *cached = malloc(size);
	// While the decoder starts: the movie's first frame kept from the last boot (CACHE_FILE), which q1logo has shown
	// since early in the boot: logo to logo, no black between (2026-12-05). Black when there is none yet.
	bool have_cache = cached && read_cache(cached, size);
	if (have_cache && draw(&bufs[1], cached, w, h) < 0)
		have_cache = false;
	if (commit(fb, &bufs[1]) < 0)
		fails++;
	else {
		mark_lit(); // the pipes are ours now: q1logo may go
		if (have_cache) {
			printf("q1splash: cached first frame on the panels\n");
			lock_fd = begin_handoff();
		}
	}
	while (frame && !stop && fails < 5 && read_full(0, frame, size) == size) {
		if (frames == 0 && (!have_cache || memcmp(frame, cached, size) != 0))
			write_cache(frame, size); // for q1logo and this, at the next boot
		if (frames == 0)
			movie_rate_begin();
		if (draw(&bufs[cur], frame, w, h) < 0 || commit(fb, &bufs[cur]) < 0) {
			fails++;
			continue;
		}
		struct timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		const double t = ts.tv_sec + ts.tv_nsec * 1e-9;
		if (frames > 0 && t - last_t > max_gap) {
			max_gap = t - last_t;
			max_at = frames;
		}
		if (frames > 0 && t - last_t > 2.0 / 60 + 0.002)
			late++;
		last_t = t;
		if (frames == 0) {
			if (lock_fd < 0) {
				mark_lit(); // also recover from a failed initial commit
				lock_fd = begin_handoff();
				if (lock_fd < 0)
					break;
			}
			printf("q1splash: first animated frame on the panels\n");
			fflush(stdout);
		}
		frames++;
		cur ^= 1;
	}
	free(cached);
	movie_rate_end(); // before the hold lock goes to Monado (hold_last_frame), and on every way out of the loop
	printf("q1splash: %d frames shown, %d failed commits, %d late (longest gap %.0f ms, before frame %d)\n", frames, fails,
	       late, max_gap * 1000, max_at);
	bool lit = true;
	if (frames > 0 && !stop && hold_last_frame(fb, &bufs[cur ^ 1], lock_fd, &lit)) {
		// Monado's now: no commit or blank from here (our buffers stay referenced by the display until its
		// first commit replaces them)
		printf("q1splash: panels handed over with the last frame\n");
	} else {
		// end black, then hand the panels over powered down (as src/q1black); no commit on panels already off,
		// it would never complete
		if (lit) {
			draw(&bufs[cur], NULL, 0, 0);
			commit(fb, &bufs[cur]);
			usleep(50000);
		}
		ioctl(fb, FBIOBLANK, FB_BLANK_POWERDOWN);
		if (frames > 0)
			printf("q1splash: panels blanked (%s)\n", stop ? "stopped" : "nothing shown in time");
	}
	if (lock_fd >= 0) {
		unlink(HOLD_FILE); // after the panels are off (already gone if Monado took them over)
		unlink(OFF_FILE);
		close(lock_fd);
	}
	close(fb);
	free(frame);
	return frames > 0 ? 0 : 1;
}
