// quest1_v4l2: the mainline V4L2 memory-to-memory encoder API, as Steam's Remote Play uses it, on the Quest 1's
// venus encoder (downstream msm_vidc of kernel 4.4, /dev/video33). LD_PRELOAD'ed into the Steam client; inert in
// any process that never opens the encoder (one compare per 'V' ioctl, mmap and close). The decoder
// (/dev/video32, for FFmpeg's v4l2m2m decoders) is quest1_vdec.c, in the same library behind the same hooks.
//
// Steam (steamui.so, CGameStreamVideoStageV4L2) opens /dev/video-enc0 (a udev symlink to the encoder) and does
// what a mainline stateful encoder takes:
//   S_FMT OUTPUT (NV12 or RGB32, the stream's size), S_FMT CAPTURE (H264 or HEVC), S_SELECTION crop, S_PARM,
//   S_CTRL: FRAME_RC_ENABLE, BITRATE_MODE (VBR), GOP_SIZE (INT_MAX: no periodic keyframe), PREPEND_SPSPPS_TO_IDR,
//   H264 profile and level or HEVC profile and level, BITRATE and BITRATE_PEAK (also while streaming),
//   REQBUFS + QUERYBUF + mmap on both queues (MMAP), QBUF the capture buffers, STREAMON both, then per frame:
//   copy the frame in (rows of plane_fmt[0].bytesperline, the UV plane right under the S_FMT height), QBUF it,
//   poll, DQBUF the bitstream, DQBUF the frame back; FORCE_KEY_FRAME when the client lost a frame.
// What msm_vidc wants instead, and what this layer does about it:
//  - USERPTR buffers backed by ION only (plane.reserved[0] = the ION fd, [1] = the offset): REQBUFS/QBUF/DQBUF go
//    to the driver as USERPTR on ION buffers allocated here; QUERYBUF and mmap are answered here (the mmap offset
//    is a cookie naming the queue and the buffer).
//  - Every buffer registered with the firmware (PREPARE_BUF) right after REQBUFS, as Android's encoder does: without
//    it the session's START asserts in the firmware (Err_Fatal, venus_venc_host_driver.c:1754; the driver brings
//    the firmware back at the next open). Found by running Android's own encoder through libhybris (omxprobe.c).
//  - STREAMON OUTPUT is held until the first raw frame is queued (Android's order: the firmware starts with a
//    frame waiting).
//  - The CAPTURE format first (it opens the firmware session): an OUTPUT S_FMT that comes first is answered here
//    and sent to the driver right after the CAPTURE one.
//  - S_FMT OUTPUT leaves bytesperline at 0 (Steam would copy every row onto the first): it is filled with venus's
//    stride (NV12: width aligned to 128; RGB32: width * 4 aligned to 128).
//  - NV12's UV plane starts at stride * scanlines (the height aligned to 32), Steam writes it at stride * height:
//    when stride * height is a whole number of pages, Steam's mapping of an OUTPUT buffer is two mappings of the
//    ION buffer, so its UV rows land where venus reads them (no copy); otherwise the UV plane is moved at QBUF.
//  - No S_SELECTION: a crop of the whole frame is accepted. No FRAME_RC_ENABLE (rate control is on with any
//    bitrate mode), GOP_SIZE is NUM_P_FRAMES (+ IDR_PERIOD 1: every intra frame an IDR), FORCE_KEY_FRAME is
//    REQUEST_IFRAME, HEVC profile and level are the private VIDC controls (other numbering).
//  - PREPEND_SPSPPS_TO_IDR is msm_vidc's HEADER_MODE "joined with every I frame" (the firmware writes the sequence
//    headers in front of each IDR). H.264 also gets picture order count type 2 (no reordering: a decoder shows
//    each frame at once), Android's low-latency setting.
//  - A sequence header buffer of its own (V4L2_QCOM_BUF_FLAG_CODECCONFIG, the SEPARATE header mode) is kept here
//    and goes back to the driver, and a keyframe that does not start with the headers gets them in front.
//  - Private buffer flags (QCOM_*, one of them the same bit as V4L2_BUF_FLAG_LAST) are cleared.
// A control the driver refuses is logged once and reported as done: Steam drops the hardware encoder on any error.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

#include "quest1_encode_clock.h"
#include "quest1_spect_client.h"
#include "quest1_v4l2.h"

#define EXPORT __attribute__((visibility("default")))

// --- msm_vidc's private V4L2 additions (kernel include/uapi/linux/{v4l2-controls,videodev2}.h)
#define VIDC_CID(n) ((V4L2_CTRL_CLASS_MPEG | 0x2000) + (n))
#define CID_IDR_PERIOD VIDC_CID(9)
#define CID_NUM_P_FRAMES VIDC_CID(10)
#define CID_REQUEST_IFRAME VIDC_CID(12)
#define CID_HEVC_PROFILE VIDC_CID(65)    // 0 main, 1 main10, 2 main still picture
#define CID_HEVC_TIER_LEVEL VIDC_CID(66) // main tier level n: 2 * (mainline's HEVC level index), up to 5.2
#define CID_H264_PIC_ORDER_CNT VIDC_CID(86)
#define CID_PRIORITY VIDC_CID(83)       // 0 realtime, 1 not
#define CID_OPERATING_RATE VIDC_CID(84) // frames per second, Q16
#define CID_PERF_LEVEL VIDC_CID(26)     // 0 nominal, 2 turbo (the core's top clock for this session)
#define HEADER_MODE_JOINED_WITH_I_FRAME 2 // msm_vidc's: the sequence headers in front of every intra frame
#define QCOM_BUF_FLAG_CODECCONFIG 0x00020000
#define BUF_FLAGS_KEPT                                                                                          \
	(V4L2_BUF_FLAG_MAPPED | V4L2_BUF_FLAG_QUEUED | V4L2_BUF_FLAG_DONE | V4L2_BUF_FLAG_KEYFRAME |              \
	 V4L2_BUF_FLAG_PFRAME | V4L2_BUF_FLAG_BFRAME | V4L2_BUF_FLAG_ERROR | V4L2_BUF_FLAG_TIMECODE |             \
	 V4L2_BUF_FLAG_TIMESTAMP_MASK | V4L2_BUF_FLAG_TSTAMP_SRC_MASK)

// --- legacy ION (kernel 4.4 staging: a handle, then a dma-buf fd)
struct ion_allocation_data {
	size_t len, align;
	unsigned int heap_id_mask, flags;
	int handle;
};
struct ion_fd_data {
	int handle, fd;
};
#define ION_IOC_ALLOC _IOWR('I', 0, struct ion_allocation_data)
#define ION_IOC_FREE _IOWR('I', 1, int)
#define ION_IOC_SHARE _IOWR('I', 4, struct ion_fd_data)
#define ION_SYSTEM_HEAP_ID 25

#define AL(x, a) (((x) + (a)-1) / (a) * (a))
#define PAGE 4096u
#define MAXBUF 32
#define MAXDEV 4
#define HDR_MAX 1024
#define COOKIE(q, i) (0x40000000u | (uint32_t)(q) << 24 | (uint32_t)(i) << 16)

enum { OUT, CAP }; // OUTPUT queue: raw frames in; CAPTURE queue: bitstream out

struct ionbuf {
	int fd;
	uint8_t *map; // ours, linear
	size_t size;
};

struct enc {
	int fd;
	dev_t rdev; // the device and node fd was opened on (a stale fd number is someone else's file now)
	ino_t ino;
	bool stale; // fd was closed behind the shim: skipped by find(), never freed (see there)
	int ion;
	bool cap_set, out_pending;
	struct v4l2_format out_fmt; // an OUTPUT S_FMT that came before the CAPTURE one
	uint32_t codec, pix, w, h;
	uint32_t stride, scan; // venus's layout of a raw frame
	uint32_t frame;        // a raw frame's size, as Steam sees it (sizeimage)
	uint32_t uv_steam, uv_venus, uv_len;
	bool remap; // Steam's mapping of a raw buffer puts its UV rows where venus reads them
	uint32_t cap_size;
	uint32_t count[2];
	struct ionbuf b[2][MAXBUF];
	uint8_t hdr[HDR_MAX];
	uint32_t hdr_len;
	bool out_on_pending; // STREAMON OUTPUT waits for the first raw frame
	uint64_t frames, keyframes, bytes;
	uint32_t refused[8];
	uint64_t t_ret; // when the last bitstream was given to Steam
	// Monado's pictures, raw frames of their own: b[OUT][sp_at + k], each in the place of Steam's buffer sp_as[k] while it is queued
	struct q1_spect sp;
	uint32_t sp_at, sp_as[SPECT_POOL];
};

// Steam asks for the PC's monitor rate (165 Hz) and feeds the encoder 100 frames a second and more, of a picture that
// has 36 to 72. Its limiter only watches how long a stage takes, so the bitstreams are given out no closer than
// this: the encoder's stage then takes that long and Steam feeds it at that rate (2026-11-10: 56 % of a core for
// Steam's process down to 44 %, the PC's picture as smooth; Steam logs "Slow framerate ... (encode)", no more).
#define ENC_MIN_PERIOD_NS (1000000000ull / 60)
#define ENC_WAIT_MS 3000 // the longest wait for a bitstream (poll)

static uint64_t now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void pace(struct enc *e)
{
	uint64_t n = now_ns();
	if (n - e->t_ret < ENC_MIN_PERIOD_NS)
		usleep((useconds_t)((ENC_MIN_PERIOD_NS - (n - e->t_ret)) / 1000));
	e->t_ret = now_ns();
}

static __thread struct q1_encode_clock enc_clock; // what Steam sees an encode take (quest1_encode_clock.h)

static struct enc *encs[MAXDEV];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static void logf_(const char *fmt, ...)
{
	char s[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(s, sizeof(s), fmt, ap);
	va_end(ap);
	fprintf(stderr, "quest1_v4l2: %s\n", s);
}

static int sys_ioctl(int fd, unsigned long req, void *arg)
{
	int r;
	do
		r = (int)syscall(SYS_ioctl, fd, req, arg);
	while (r < 0 && errno == EINTR);
	return r;
}

static void *sys_mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
	return (void *)syscall(SYS_mmap, addr, len, prot, flags, fd, off);
}

// the encoder's device number: the first video node whose card is msm_venc_<soc> (its sysfs name is empty)
static dev_t venc_dev;

static bool is_venc(int fd, const struct stat *st)
{
	if (!S_ISCHR(st->st_mode))
		return false;
	if (venc_dev)
		return st->st_rdev == venc_dev;
	struct v4l2_capability cap;
	memset(&cap, 0, sizeof(cap));
	if (major(st->st_rdev) != 81 || sys_ioctl(fd, VIDIOC_QUERYCAP, &cap) < 0 ||
	    strncmp((const char *)cap.card, "msm_venc", 8))
		return false;
	venc_dev = st->st_rdev;
	return true;
}

// The encoder tracked for fd, after a check that fd is still that device: a process can close it without going
// through close() here (Chromium's GPU process probes the encoder in Steam's webhelper), and the number is then
// another file's. Without the check, a shared memory region that got the number was "mapped" as an encoder
// buffer (EINVAL, no system call): the webhelper's GPU process lost its raster contexts, fonts and images, i.e.
// Steam's UI drew white panels and pages without text (2026-11-17). Such an entry is only marked and skipped from
// then on, never freed here: another thread may be in the middle of the real close (the decoder closes in the
// background), and freeing its buffers twice closes other files' fds (a first version did that; the headset froze
// during a Steam Link start right after).
static struct enc *find(int fd)
{
	for (int i = 0; i < MAXDEV; i++) {
		struct enc *e = __atomic_load_n(&encs[i], __ATOMIC_ACQUIRE);
		if (e && e->fd == fd && !__atomic_load_n(&e->stale, __ATOMIC_ACQUIRE)) {
			struct stat st;
			if (fstat(fd, &st) == 0 && S_ISCHR(st.st_mode) && st.st_rdev == e->rdev && st.st_ino == e->ino)
				return e;
			if (!__atomic_exchange_n(&e->stale, true, __ATOMIC_ACQ_REL))
				logf_("fd %d is no longer the encoder (closed behind the shim): skipped from now on", fd);
		}
	}
	return NULL;
}

// an fd of the encoder not seen yet: track it
static struct enc *adopt(int fd)
{
	struct stat st;
	if (fstat(fd, &st) < 0 || !is_venc(fd, &st))
		return NULL;
	struct enc *e = calloc(1, sizeof(*e));
	if (!e)
		return NULL; // the call goes to the driver as is
	e->fd = fd;
	q1_spect_init(&e->sp, q1_sys_poll);
	e->rdev = st.st_rdev;
	e->ino = st.st_ino;
	e->ion = open("/dev/ion", O_RDONLY | O_CLOEXEC);
	if (e->ion < 0)
		logf_("/dev/ion: %s (the encoder's buffers cannot be made)", strerror(errno));
	pthread_mutex_lock(&lock);
	int i = 0; // a free slot, or a stale entry's (left allocated: it may still be in use, see find())
	while (i < MAXDEV && encs[i] && !__atomic_load_n(&encs[i]->stale, __ATOMIC_ACQUIRE))
		i++;
	if (i < MAXDEV)
		__atomic_store_n(&encs[i], e, __ATOMIC_RELEASE);
	pthread_mutex_unlock(&lock);
	if (i == MAXDEV) {
		close(e->ion);
		free(e);
		return NULL;
	}
	return e;
}

static int ion_alloc(struct enc *e, size_t len, struct ionbuf *b)
{
	len = AL(len, PAGE);
	struct ion_allocation_data a = {.len = len, .align = PAGE, .heap_id_mask = 1u << ION_SYSTEM_HEAP_ID};
	if (sys_ioctl(e->ion, ION_IOC_ALLOC, &a) < 0)
		return -1;
	struct ion_fd_data f = {.handle = a.handle};
	int r = sys_ioctl(e->ion, ION_IOC_SHARE, &f);
	sys_ioctl(e->ion, ION_IOC_FREE, &a.handle); // the fd keeps the buffer
	if (r < 0)
		return -1;
	b->map = sys_mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, f.fd, 0);
	if (b->map == MAP_FAILED) {
		close(f.fd);
		return -1;
	}
	b->fd = f.fd;
	b->size = len;
	return 0;
}

static void free_bufs(struct enc *e, int q)
{
	for (uint32_t i = 0; i < e->count[q]; i++) {
		munmap(e->b[q][i].map, e->b[q][i].size);
		close(e->b[q][i].fd);
	}
	e->count[q] = 0;
	if (q == OUT) {
		for (uint32_t k = 0; k < e->sp.n; k++) {
			munmap(e->b[OUT][e->sp_at + k].map, e->b[OUT][e->sp_at + k].size);
			close(e->b[OUT][e->sp_at + k].fd);
		}
		q1_spect_leave(&e->sp);
		q1_spect_init(&e->sp, q1_sys_poll);
	}
}

#define ENC_GRAVE 4
static void forget(struct enc *e)
{
	pthread_mutex_lock(&lock);
	for (int i = 0; i < MAXDEV; i++)
		if (encs[i] == e)
			__atomic_store_n(&encs[i], NULL, __ATOMIC_RELEASE);
	pthread_mutex_unlock(&lock);
	if (e->frames)
		logf_("encoder closed: %llu frames, %llu keyframes, %.1f kB per frame", (unsigned long long)e->frames,
		      (unsigned long long)e->keyframes, e->bytes / 1024.0 / e->frames);
	free_bufs(e, OUT);
	free_bufs(e, CAP);
	if (e->ion >= 0)
		close(e->ion);
	// The struct itself goes ENC_GRAVE closes later: find() reads it without a lock, after taking it from encs[], for every call the
	// shim sees (as q1dec_forget, quest1_vdec.c)
	static struct enc *grave[ENC_GRAVE];
	static unsigned grave_n;
	pthread_mutex_lock(&lock);
	struct enc *old = grave[grave_n % ENC_GRAVE];
	grave[grave_n++ % ENC_GRAVE] = e;
	pthread_mutex_unlock(&lock);
	free(old);
}

static int qof(uint32_t type)
{
	return type == V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE ? OUT : type == V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE ? CAP : -1;
}

static const char *fourcc(uint32_t f, char *s)
{
	for (int i = 0; i < 4; i++)
		s[i] = (char)(f >> (8 * i));
	s[4] = 0;
	return s;
}

// --- formats

// venus's layout of a raw frame of this format and size (msm_media_info.h); false if not handled
static bool layout(struct enc *e, uint32_t pix, uint32_t w, uint32_t h)
{
	e->pix = pix, e->w = w, e->h = h;
	e->remap = false;
	e->uv_len = 0;
	switch (pix) {
	case V4L2_PIX_FMT_NV12:
	case V4L2_PIX_FMT_NV21: {
		e->stride = AL(w, 128);
		e->scan = AL(h, 32);
		uint32_t uv_scan = AL((h + 1) / 2, 16);
		// what VENUS_BUFFER_SIZE gives, with room for its extradata (the driver's own size replaces it)
		uint32_t extra = 8 * e->stride > 64 * 1024 ? 8 * e->stride : 64 * 1024;
		e->frame = AL(e->stride * e->scan + e->stride * uv_scan + PAGE + extra, PAGE);
		e->uv_steam = e->stride * h;
		e->uv_venus = e->stride * e->scan;
		e->uv_len = e->stride * ((h + 1) / 2);
		e->remap = e->uv_steam != e->uv_venus && e->uv_steam % PAGE == 0;
		return true;
	}
	case V4L2_PIX_FMT_RGB32:
		e->stride = AL(w * 4, 128);
		e->scan = AL(h, 32);
		e->frame = AL(e->stride * e->scan, PAGE);
		return true;
	}
	return false;
}

static int set_ctrl(struct enc *e, uint32_t id, int32_t v)
{
	struct v4l2_control c = {.id = id, .value = v};
	return sys_ioctl(e->fd, VIDIOC_S_CTRL, &c);
}

static void fill_out_fmt(struct enc *e, struct v4l2_format *f)
{
	struct v4l2_pix_format_mplane *p = &f->fmt.pix_mp;
	p->field = V4L2_FIELD_NONE;
	p->num_planes = 1;
	p->plane_fmt[0].bytesperline = e->stride;
	p->plane_fmt[0].sizeimage = e->frame;
	memset(p->plane_fmt[0].reserved, 0, sizeof(p->plane_fmt[0].reserved));
}

static int set_out_fmt(struct enc *e, struct v4l2_format *f)
{
	struct v4l2_format d = *f;
	if (sys_ioctl(e->fd, VIDIOC_S_FMT, &d) < 0) {
		int err = errno;
		char s[5];
		logf_("S_FMT OUTPUT %s %ux%u: %s", fourcc(f->fmt.pix_mp.pixelformat, s), f->fmt.pix_mp.width,
		      f->fmt.pix_mp.height, strerror(err));
		errno = err;
		return -1;
	}
	if (d.fmt.pix_mp.plane_fmt[0].sizeimage > e->frame)
		e->frame = AL(d.fmt.pix_mp.plane_fmt[0].sizeimage, PAGE);
	// a live stream's session (open now, after the OUTPUT format): realtime priority and the core's top clock, as the
	// decoder's low latency does (quest1_vdec.c). Remote Play's spectator stalled on the encoder: Steam's "Slow
	// framerate ... (encode)" at 17 ms a frame, 2026-12-04.
	static const struct {
		uint32_t id;
		int32_t v;
	} lat[] = {{CID_PRIORITY, 0}, {CID_OPERATING_RATE, 90 << 16}, {CID_PERF_LEVEL, 2}};
	for (size_t i = 0; i < sizeof(lat) / sizeof(lat[0]); i++)
		if (set_ctrl(e, lat[i].id, lat[i].v) < 0)
			logf_("control 0x%x = %d (live stream): %s", lat[i].id, lat[i].v, strerror(errno));
	fill_out_fmt(e, f);
	return 0;
}

static int s_fmt(struct enc *e, struct v4l2_format *f)
{
	int q = qof(f->type);
	if (q == OUT) {
		if (!layout(e, f->fmt.pix_mp.pixelformat, f->fmt.pix_mp.width, f->fmt.pix_mp.height)) {
			errno = EINVAL;
			return -1;
		}
		if (!e->cap_set) { // answered now, sent after the CAPTURE format
			fill_out_fmt(e, f);
			e->out_fmt = *f;
			e->out_pending = true;
			return 0;
		}
		return set_out_fmt(e, f);
	}
	if (q != CAP)
		return sys_ioctl(e->fd, VIDIOC_S_FMT, f);
	if (sys_ioctl(e->fd, VIDIOC_S_FMT, f) < 0) {
		int err = errno;
		char s[5];
		logf_("S_FMT CAPTURE %s %ux%u: %s", fourcc(f->fmt.pix_mp.pixelformat, s), f->fmt.pix_mp.width,
		      f->fmt.pix_mp.height, strerror(err));
		errno = err;
		return -1;
	}
	e->cap_set = true;
	e->codec = f->fmt.pix_mp.pixelformat;
	e->cap_size = f->fmt.pix_mp.plane_fmt[0].sizeimage;
	e->hdr_len = 0;
	set_ctrl(e, CID_IDR_PERIOD, 1); // every intra frame an IDR: a forced keyframe is a decoder's entry point
	// the sequence headers in every IDR, as Steam asks (PREPEND_SPSPPS_TO_IDR), from the firmware itself
	set_ctrl(e, V4L2_CID_MPEG_VIDEO_HEADER_MODE, HEADER_MODE_JOINED_WITH_I_FRAME);
	if (e->codec == V4L2_PIX_FMT_H264) // POC type 2: no reordering, a decoder shows each frame at once (Android's low latency)
		set_ctrl(e, CID_H264_PIC_ORDER_CNT, 2);
	if (e->out_pending) {
		e->out_pending = false;
		if (set_out_fmt(e, &e->out_fmt) < 0)
			return -1;
	}
	return 0;
}

// --- controls

static int s_ctrl(struct enc *e, struct v4l2_control *c)
{
	uint32_t id = c->id;
	int32_t v = c->value;
	switch (id) {
	case V4L2_CID_MPEG_VIDEO_FRAME_RC_ENABLE:
		return 0; // rate control is on with any bitrate mode
	case V4L2_CID_MPEG_VIDEO_PREPEND_SPSPPS_TO_IDR:
		id = V4L2_CID_MPEG_VIDEO_HEADER_MODE;
		v = v ? HEADER_MODE_JOINED_WITH_I_FRAME : V4L2_MPEG_VIDEO_HEADER_MODE_SEPARATE;
		break;
	case V4L2_CID_MPEG_VIDEO_GOP_SIZE:
		id = CID_NUM_P_FRAMES;
		v = v > 0 ? v - 1 : 0;
		break;
	case V4L2_CID_MPEG_VIDEO_FORCE_KEY_FRAME:
		id = CID_REQUEST_IFRAME;
		v = 0;
		break;
	case V4L2_CID_MPEG_VIDEO_HEVC_PROFILE:
		id = CID_HEVC_PROFILE;
		v = v == V4L2_MPEG_VIDEO_HEVC_PROFILE_MAIN_10 ? 1 : v == V4L2_MPEG_VIDEO_HEVC_PROFILE_MAIN_STILL_PICTURE ? 2 : 0;
		break;
	case V4L2_CID_MPEG_VIDEO_HEVC_LEVEL:
		id = CID_HEVC_TIER_LEVEL;
		v = 2 * v > 18 ? 18 : 2 * v;
		break;
	}
	if (set_ctrl(e, id, v) == 0)
		return 0;
	int err = errno;
	bool seen = false;
	for (int i = 0; i < 8 && e->refused[i] && !seen; i++)
		seen = e->refused[i] == c->id;
	for (int i = 0; i < 8 && !seen; i++)
		if (!e->refused[i]) {
			e->refused[i] = c->id;
			break;
		}
	if (!seen)
		logf_("control 0x%x = %d (sent as 0x%x = %d) refused: %s; carrying on", c->id, c->value, id, v,
		      strerror(err));
	return 0;
}

// --- buffers

static void to_driver(struct enc *e, int q, const struct v4l2_buffer *b, struct v4l2_buffer *d, struct v4l2_plane *p);
static uint32_t spect_buffers(struct enc *e, struct ionbuf b[SPECT_POOL]);

//! REQBUFS, with `ns` raw frames of Monado's (sb) beside Steam's: all of them, or an error and none
static int reqbufs_with(struct enc *e, struct v4l2_requestbuffers *rb, int q, const struct ionbuf *sb, uint32_t ns)
{
	struct v4l2_requestbuffers d = *rb;
	d.memory = V4L2_MEMORY_USERPTR;
	d.count += ns;
	int r = sys_ioctl(e->fd, VIDIOC_REQBUFS, &d), err = errno;
	const uint32_t all = d.count;
	if (!ns && r == 0)
		free_bufs(e, q);
	if (ns) { // (an encoder that had none: reqbufs) theirs are those after Steam's
		e->sp_at = r == 0 && all > ns && all <= MAXBUF ? all - ns : 0;
		memcpy(&e->b[OUT][e->sp_at], sb, ns * sizeof(*sb));
	}
	if (r < 0) {
		logf_("REQBUFS %s %u: %s", q == OUT ? "OUTPUT" : "CAPTURE", rb->count + ns, strerror(err));
		goto fail;
	}
	if (all > MAXBUF || (ns && all <= ns)) {
		err = ENOMEM;
		goto fail;
	}
	d.count = all - ns;
	if (q == CAP && !e->cap_size) {
		struct v4l2_format f = {.type = rb->type};
		if (sys_ioctl(e->fd, VIDIOC_G_FMT, &f) == 0)
			e->cap_size = f.fmt.pix_mp.plane_fmt[0].sizeimage;
	}
	size_t size = q == CAP ? e->cap_size : e->frame + (e->remap ? e->uv_venus - e->uv_steam : 0);
	for (uint32_t i = 0; i < d.count; i++) {
		if (e->ion < 0 || ion_alloc(e, size, &e->b[q][i]) < 0) {
			logf_("ION buffer of %zu bytes: %s", size, strerror(errno));
			err = ENOMEM;
			goto fail;
		}
		e->count[q] = i + 1;
	}
	// registered with the firmware now, as Android's encoder does: the session's START asserts
	// (venus_venc_host_driver.c:1754) when its bitstream buffers were not set before it
	for (uint32_t i = 0; i < all; i++) {
		struct v4l2_buffer b = {.index = i, .type = rb->type, .memory = V4L2_MEMORY_MMAP}, db;
		struct v4l2_plane p;
		to_driver(e, q, &b, &db, &p);
		if (sys_ioctl(e->fd, VIDIOC_PREPARE_BUF, &db) < 0) {
			err = errno;
			logf_("PREPARE_BUF %s %u: %s", q == OUT ? "OUTPUT" : "CAPTURE", i, strerror(err));
			if (i >= d.count)
				goto fail;
		}
	}
	rb->count = d.count;
	if (d.count) {
		char s[5];
		if (q == OUT)
			logf_("raw frames: %s %ux%u, stride %u, %u lines, %u buffers%s%s", fourcc(e->pix, s), e->w, e->h,
			      e->stride, e->scan, d.count, ns ? " and Monado's 4" : "",
			      e->uv_len && e->uv_steam != e->uv_venus ? e->remap ? ", UV plane remapped" : ", UV plane moved"
			                                              : "");
		else
			logf_("bitstream: %s, %u buffers of %zu kB", fourcc(e->codec, s), d.count, size / 1024);
	}
	return 0;
fail:
	if (r == 0) { // the driver lets go of them first
		struct v4l2_requestbuffers none = {.type = rb->type, .memory = V4L2_MEMORY_USERPTR};
		sys_ioctl(e->fd, VIDIOC_REQBUFS, &none);
	}
	if (r == 0 || ns)
		free_bufs(e, q);
	errno = err;
	return -1;
}

static int reqbufs(struct enc *e, struct v4l2_requestbuffers *rb)
{
	int q = qof(rb->type);
	if (q < 0 || rb->memory != V4L2_MEMORY_MMAP)
		return sys_ioctl(e->fd, VIDIOC_REQBUFS, rb);
	// Monado's own frames beside Steam's (spect_buffers), in an encoder that has none yet
	struct ionbuf sb[SPECT_POOL];
	const uint32_t ns = q == OUT && rb->count && !e->count[OUT] && !e->sp.n ? spect_buffers(e, sb) : 0;
	if (ns) {
		struct v4l2_requestbuffers with = *rb;
		if (reqbufs_with(e, &with, q, sb, ns) == 0) {
			*rb = with;
			return 0;
		}
		logf_("spectator: the encoder does not take Monado's buffers: its pictures are copied");
	}
	return reqbufs_with(e, rb, q, NULL, 0);
}

static bool mine(struct enc *e, struct v4l2_buffer *b, int *q)
{
	*q = qof(b->type);
	return *q >= 0 && b->memory == V4L2_MEMORY_MMAP && b->index < e->count[*q] && b->length >= 1 && b->m.planes;
}

// the size Steam's mapping of a buffer has
static uint32_t view_size(struct enc *e, int q, uint32_t i)
{
	return q == OUT ? e->frame : (uint32_t)e->b[q][i].size;
}

static int querybuf(struct enc *e, struct v4l2_buffer *b)
{
	int q;
	if (!mine(e, b, &q))
		return sys_ioctl(e->fd, VIDIOC_QUERYBUF, b);
	struct v4l2_plane *p = &b->m.planes[0];
	memset(p, 0, sizeof(*p));
	p->length = view_size(e, q, b->index);
	p->m.mem_offset = COOKIE(q, b->index);
	b->length = 1;
	b->flags = V4L2_BUF_FLAG_MAPPED | V4L2_BUF_FLAG_TIMESTAMP_COPY;
	return 0;
}

static void *map_buf(struct enc *e, void *addr, size_t len, int prot, int flags, off_t off)
{
	uint32_t c = (uint32_t)off;
	int q = (c >> 24) & 0x3f, i = (c >> 16) & 0xff;
	if ((c & 0xc000ffffu) != 0x40000000u || q > CAP || i >= (int)e->count[q] || len > view_size(e, q, i)) {
		errno = EINVAL;
		return MAP_FAILED;
	}
	struct ionbuf *b = &e->b[q][i];
	flags = (flags & ~MAP_PRIVATE) | MAP_SHARED;
	if (q == CAP || !e->remap)
		return sys_mmap(addr, len, prot, flags, b->fd, 0);
	// Steam's rows [0, h) are the buffer's; what follows (its UV plane) is the buffer from stride * scanlines
	uint8_t *v = sys_mmap(addr, len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | (flags & MAP_FIXED), -1, 0);
	if (v == MAP_FAILED)
		return v;
	if (sys_mmap(v, e->uv_steam, prot, MAP_SHARED | MAP_FIXED, b->fd, 0) == MAP_FAILED ||
	    (len > e->uv_steam &&
	     sys_mmap(v + e->uv_steam, len - e->uv_steam, prot, MAP_SHARED | MAP_FIXED, b->fd, e->uv_venus) == MAP_FAILED)) {
		int err = errno;
		munmap(v, len);
		errno = err;
		return MAP_FAILED;
	}
	return v;
}

static void to_driver(struct enc *e, int q, const struct v4l2_buffer *b, struct v4l2_buffer *d, struct v4l2_plane *p)
{
	struct ionbuf *ib = &e->b[q][b->index];
	*d = *b;
	memset(p, 0, sizeof(*p));
	d->memory = V4L2_MEMORY_USERPTR;
	d->m.planes = p;
	d->length = 1;
	p->m.userptr = (unsigned long)ib->map;
	p->length = (uint32_t)ib->size;
	p->reserved[0] = (uint32_t)ib->fd;
	p->reserved[1] = 0;
}

// --- Steam's VR stream (Remote Play spectator in Frame mode): Monado's pictures, encoded ---
//
// Steam encodes what IVROverlayView gives it (src/rpspectator/quest1_overlayview.c): an OpenGL texture it turns into
// NV12 on llvmpipe and reads back. The headset's VR view already exists as NV12: Monado draws it. So while the proxy says the
// spectator is on, each raw frame Steam queues is replaced here, and the proxy's texture never changes.
//
// Since 2026-12-24 by the very buffer that Monado drew it into (quest1_spect_client.h): as Steam sets the encoder up, Monado's buffers are
// registered with the driver as raw frames beside Steam's own, and one of those is queued in the place of Steam's. No copy (it was two of
// 1.4 MB for each frame), and a frame for each new picture: Steam asks for 60 a second and waits here for the next one, where a picture
// was copied, encoded and sent twice.
//
// Without those buffers (an older Monado, or one that started again meanwhile): out of Monado's file, the one q1screencast streams, copied
// into Steam's buffer as venus lays it out. Without a new picture for 0.5 s: dark blue (#1b2838), as before.
#define SPECT_FILE "/dev/shm/quest1-spectator"
#define SPECT_MAGIC 0x32535051u // "QPS2": NV12, BT.709 full range
#define SPECT_HEADER 4096
#define SPECT_STALE_MS 500
#define SPECT_NEXT_MS 34 // the longest wait for the next picture: one of 30 a second
struct spect_header {
	uint32_t magic, width, height, stride, frame_bytes;
	uint32_t index, seq;
};

static int64_t spect_until_ms; // the proxy's last request + 0.5 s, CLOCK_MONOTONIC

//! Called by the IVROverlayView proxy for each view it serves Steam's VR stream
EXPORT void quest1_v4l2_spectator(void)
{
	__atomic_store_n(&spect_until_ms, (int64_t)(now_ns() / 1000000) + SPECT_STALE_MS, __ATOMIC_RELAXED);
}

//! Monado's buffers for an encoder that is being set up while the spectator is on, into b: how many (0: none, the file then)
static uint32_t spect_buffers(struct enc *e, struct ionbuf b[SPECT_POOL])
{
	int fds[SPECT_POOL];
	// (Steam asked for a view just before; its encoder can take a while to come)
	const int64_t until = __atomic_load_n(&spect_until_ms, __ATOMIC_RELAXED);
	if (!until || (int64_t)(now_ns() / 1000000) > until + 10000 || e->pix != V4L2_PIX_FMT_NV12)
		return 0;
	if (!q1_spect_connect(&e->sp, e->w, e->h, e->stride, e->scan, e->frame, fds, 1500)) {
		logf_("spectator: no buffers of Monado's: its pictures are copied");
		return 0;
	}
	for (uint32_t k = 0; k < SPECT_POOL; k++) {
		off_t size = lseek(fds[k], 0, SEEK_END); // (a dma-buf's)
		b[k].fd = fds[k];
		b[k].size = size > 0 ? (size_t)size : e->frame;
		// for its address, by which the driver knows a buffer: nothing here reads it
		b[k].map = b[k].size >= e->frame ? sys_mmap(NULL, b[k].size, PROT_READ, MAP_SHARED, fds[k], 0) : MAP_FAILED;
		if (b[k].map == MAP_FAILED) {
			logf_("spectator: a buffer of Monado's of %zu bytes for a frame of %u: %s; its pictures are copied", b[k].size, e->frame,
			      strerror(errno));
			for (uint32_t i = 0; i < SPECT_POOL; i++) {
				if (i < k)
					munmap(b[i].map, b[i].size);
				close(fds[i]);
			}
			q1_spect_leave(&e->sp);
			q1_spect_init(&e->sp, q1_sys_poll);
			return 0;
		}
	}
	return SPECT_POOL;
}

static struct {
	const struct spect_header *map;
	size_t size;
	ino_t ino;
	uint32_t seq;
	uint64_t fresh; // when seq last changed
} spf;

static const struct spect_header *spect_map(void)
{
	struct stat st;
	if (stat(SPECT_FILE, &st) != 0)
		return NULL;
	if (!spf.map || st.st_ino != spf.ino) {
		if (spf.map)
			munmap((void *)spf.map, spf.size);
		spf.map = NULL;
		int fd = open(SPECT_FILE, O_RDONLY | O_CLOEXEC);
		if (fd < 0)
			return NULL;
		void *m = st.st_size >= SPECT_HEADER ? sys_mmap(NULL, st.st_size, PROT_READ, MAP_SHARED, fd, 0) : MAP_FAILED;
		syscall(SYS_close, fd);
		if (m == MAP_FAILED)
			return NULL;
		const struct spect_header *h = m;
		if (h->magic != SPECT_MAGIC || h->stride < h->width || h->frame_bytes < h->stride * h->height * 3 / 2 ||
		    SPECT_HEADER + 2 * (uint64_t)h->frame_bytes > (uint64_t)st.st_size) {
			munmap(m, st.st_size);
			return NULL;
		}
		spf.map = h;
		spf.size = st.st_size;
		spf.ino = st.st_ino;
	}
	return spf.map;
}

//! The file's picture, a new one if it comes within SPECT_NEXT_MS; NULL: none for a while
static const struct spect_header *spect_next(void)
{
	const uint64_t t0 = now_ns();
	for (;;) {
		const struct spect_header *h = spect_map();
		uint32_t seq = h ? __atomic_load_n(&h->seq, __ATOMIC_ACQUIRE) : 0;
		const uint64_t now = now_ns();
		const bool new = seq && seq != spf.seq;
		if (new) {
			spf.seq = seq;
			spf.fresh = now;
		}
		if (new || !seq || now - t0 >= SPECT_NEXT_MS * 1000000ull)
			return seq && now - spf.fresh <= SPECT_STALE_MS * 1000000ull ? h : NULL;
		usleep(2000);
	}
}

//! Whether this raw frame of Steam's is to be the spectator's
static bool spect_on(const struct enc *e)
{
	return (int64_t)(now_ns() / 1000000) <= __atomic_load_n(&spect_until_ms, __ATOMIC_RELAXED) && e->pix == V4L2_PIX_FMT_NV12;
}

//! Fills a raw frame buffer of Steam's with the spectator's picture: out of the file, the last one of Monado's that the encoder still has, or
//! dark blue
static void spect_fill(struct enc *e, struct ionbuf *b)
{
	uint8_t *y = b->map, *uv = (uint8_t *)b->map + e->uv_venus;
	const int cur = e->sp.cur;
	if (cur >= 0 && e->sp.in_enc[cur] && now_ns() - e->sp.came_ns <= SPECT_STALE_MS * 1000000ull) {
		memcpy(b->map, e->b[OUT][e->sp_at + (uint32_t)cur].map, (size_t)e->stride * (e->scan + e->h / 2));
		return;
	}
	const struct spect_header *h = e->sp.sock < 0 ? spect_next() : NULL;
	if (h && h->width == e->w && h->height == e->h) {
		const uint8_t *f = (const uint8_t *)h + SPECT_HEADER + (size_t)(h->index & 1) * h->frame_bytes;
		const uint8_t *fuv = f + (size_t)h->stride * h->height;
		for (uint32_t j = 0; j < e->h; j++)
			memcpy(y + (size_t)j * e->stride, f + (size_t)j * h->stride, e->w);
		for (uint32_t j = 0; j < e->h / 2; j++)
			memcpy(uv + (size_t)j * e->stride, fuv + (size_t)j * h->stride, e->w);
	} else {
		// #1b2838 in BT.709 full range: Y 38, U 137, V 121
		for (uint32_t j = 0; j < e->h; j++)
			memset(y + (size_t)j * e->stride, 38, e->w);
		for (uint32_t j = 0; j < e->h / 2; j++) {
			uint8_t *r = uv + (size_t)j * e->stride;
			for (uint32_t i = 0; i + 1 < e->w; i += 2)
				r[i] = 137, r[i + 1] = 121;
		}
	}
}

//! Queues Monado's picture in the place of Steam's raw frame b. False: none is there, or the driver does not take it
static bool spect_queue(struct enc *e, const struct v4l2_buffer *b, struct v4l2_buffer *d, struct v4l2_plane *p)
{
	const int k = e->sp.n ? q1_spect_take(&e->sp, now_ns, SPECT_NEXT_MS, SPECT_STALE_MS * 1000000ull) : -1;
	if (k < 0)
		return false;
	struct v4l2_buffer m = *b;
	m.index = e->sp_at + (uint32_t)k;
	to_driver(e, OUT, &m, d, p);
	p->bytesused = e->frame;
	if (sys_ioctl(e->fd, VIDIOC_QBUF, d) < 0) {
		logf_("spectator: QBUF of Monado's buffer %d: %s; its pictures are copied", k, strerror(errno));
		q1_spect_leave(&e->sp); // (Monado goes on with the file)
		e->sp.cur = -1;
		return false;
	}
	q1_spect_queued(&e->sp, k);
	e->sp_as[k] = b->index;
	return true;
}

static int qbuf(struct enc *e, struct v4l2_buffer *b)
{
	int q;
	if (!mine(e, b, &q))
		return sys_ioctl(e->fd, VIDIOC_QBUF, b);
	struct v4l2_buffer d;
	struct v4l2_plane p;
	const bool spect = q == OUT && spect_on(e);
	if (q == OUT)
		q1_encode_queued(&enc_clock);
	if (!spect || !spect_queue(e, b, &d, &p)) {
		to_driver(e, q, b, &d, &p);
		if (q == OUT) {
			if (spect)
				spect_fill(e, &e->b[q][b->index]); // written where venus reads it
			else if (e->uv_len && e->uv_steam != e->uv_venus && !e->remap)
				memmove(e->b[q][b->index].map + e->uv_venus, e->b[q][b->index].map + e->uv_steam, e->uv_len);
			p.bytesused = e->frame;
		}
		if (sys_ioctl(e->fd, VIDIOC_QBUF, &d) < 0) {
			int err = errno;
			logf_("QBUF %s %u: %s", q == OUT ? "OUTPUT" : "CAPTURE", b->index, strerror(err));
			errno = err;
			return -1;
		}
	}
	b->flags = (d.flags & BUF_FLAGS_KEPT) | V4L2_BUF_FLAG_QUEUED;
	if (q == OUT && e->out_on_pending) {
		e->out_on_pending = false;
		int t = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
		if (sys_ioctl(e->fd, VIDIOC_STREAMON, &t) < 0) {
			int err = errno;
			logf_("STREAMON OUTPUT (at the first frame): %s", strerror(err));
			errno = err;
			return -1;
		}
	}
	return 0;
}

// does the bitstream start with a parameter set (H.264 SPS, HEVC VPS)?
static bool starts_with_headers(struct enc *e, const uint8_t *p, uint32_t n)
{
	uint32_t i = 0;
	while (i + 3 < n && !(p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1))
		i++;
	if (i + 3 >= n)
		return false;
	uint8_t nal = p[i + 3];
	return e->codec == V4L2_PIX_FMT_HEVC ? ((nal >> 1) & 0x3f) == 32 : (nal & 0x1f) == 7;
}

static int dqbuf(struct enc *e, struct v4l2_buffer *b)
{
	int q;
	if (!mine(e, b, &q))
		return sys_ioctl(e->fd, VIDIOC_DQBUF, b);
	struct v4l2_plane *sp = b->m.planes;
	struct v4l2_buffer d;
	struct v4l2_plane p;
	for (;;) {
		d = *b;
		memset(&p, 0, sizeof(p));
		d.memory = V4L2_MEMORY_USERPTR;
		d.m.planes = &p;
		d.length = 1;
		if (sys_ioctl(e->fd, VIDIOC_DQBUF, &d) < 0)
			return -1;
		if (q == OUT || d.index >= e->count[q] || !(d.flags & QCOM_BUF_FLAG_CODECCONFIG))
			break;
		// the sequence headers alone: kept for the keyframes, the buffer goes straight back
		struct ionbuf *ib = &e->b[q][d.index];
		uint32_t n = p.bytesused;
		if (p.data_offset < ib->size && n <= ib->size - p.data_offset && n <= HDR_MAX) {
			memcpy(e->hdr, ib->map + p.data_offset, n);
			e->hdr_len = n;
		} else {
			logf_("sequence headers of %u bytes not kept", n);
		}
		struct v4l2_buffer r = *b;
		r.index = d.index;
		struct v4l2_buffer rd;
		struct v4l2_plane rp;
		to_driver(e, q, &r, &rd, &rp);
		if (sys_ioctl(e->fd, VIDIOC_QBUF, &rd) < 0) {
			logf_("QBUF CAPTURE %u (after the headers): %s", d.index, strerror(errno));
			return -1;
		}
		struct pollfd pf = {.fd = e->fd, .events = POLLIN};
		q1_sys_poll(&pf, 1, 1000); // a frame follows at once; DQBUF itself waits or says EAGAIN
	}
	if (q == OUT && d.index >= e->sp_at && d.index - e->sp_at < e->sp.n) { // Monado's, in the place of Steam's
		const uint32_t k = d.index - e->sp_at;
		q1_spect_done(&e->sp, (int)k);
		d.index = e->sp_as[k];
	}
	if (d.index >= e->count[q]) {
		errno = EINVAL;
		return -1;
	}
	struct ionbuf *ib = &e->b[q][d.index];
	uint32_t n = p.bytesused;
	if (q == CAP) {
		if (p.data_offset && p.data_offset < ib->size) {
			if (n > ib->size - p.data_offset)
				n = (uint32_t)(ib->size - p.data_offset);
			memmove(ib->map, ib->map + p.data_offset, n);
		}
		if (d.flags & V4L2_BUF_FLAG_KEYFRAME) {
			e->keyframes++;
			if (e->hdr_len && n + e->hdr_len <= ib->size && !starts_with_headers(e, ib->map, n)) {
				memmove(ib->map + e->hdr_len, ib->map, n);
				memcpy(ib->map, e->hdr, e->hdr_len);
				n += e->hdr_len;
			}
		}
		e->frames++;
		e->bytes += n;
		pace(e);
		q1_encode_done(&enc_clock);
	} else {
		n = 0;
	}
	b->index = d.index;
	b->flags = d.flags & BUF_FLAGS_KEPT & ~V4L2_BUF_FLAG_QUEUED;
	b->field = d.field;
	b->timestamp = d.timestamp;
	b->timecode = d.timecode;
	b->sequence = d.sequence;
	b->length = 1;
	b->m.planes = sp;
	memset(sp, 0, sizeof(*sp));
	sp->bytesused = n;
	sp->length = view_size(e, q, d.index);
	sp->m.mem_offset = COOKIE(q, d.index);
	return 0;
}

static int s_selection(struct enc *e, struct v4l2_selection *s)
{
	if (s->type != V4L2_BUF_TYPE_VIDEO_OUTPUT && s->type != V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE)
		return sys_ioctl(e->fd, VIDIOC_S_SELECTION, s);
	if (s->r.left || s->r.top || (e->w && ((uint32_t)s->r.width != e->w || s->r.height != e->h)))
		logf_("crop %ux%u+%d+%d of %ux%u not supported: the whole frame is encoded", s->r.width, s->r.height,
		      s->r.left, s->r.top, e->w, e->h);
	s->r.left = s->r.top = 0;
	s->r.width = e->w;
	s->r.height = e->h;
	return 0;
}

// --- the hooks

EXPORT int ioctl(int fd, unsigned long req, ...)
{
	va_list ap;
	va_start(ap, req);
	void *arg = va_arg(ap, void *);
	va_end(ap);
	if (_IOC_TYPE(req) != 'V') {
		int r = sys_ioctl(fd, req, arg);
		// DMA_BUF_IOCTL_SYNC, which this kernel's dma-bufs do not have: the decoder's driver has already made the
		// frame ready for the CPU when it gave the buffer back, and Steam's stream client logs each refusal
		if (r < 0 && errno == ENOTTY && req == _IOW('b', 0, uint64_t))
			return 0;
		return r;
	}
	struct enc *e = find(fd);
	if (!e) {
		struct q1dec *d = q1dec_find(fd);
		if (d || (!(e = adopt(fd)) && (d = q1dec_adopt(fd))))
			return q1dec_ioctl(d, req, arg);
		if (!e)
			return sys_ioctl(fd, req, arg);
	}
	switch (req) {
	case VIDIOC_S_FMT:
		return s_fmt(e, arg);
	case VIDIOC_S_CTRL:
		return s_ctrl(e, arg);
	case VIDIOC_REQBUFS:
		return reqbufs(e, arg);
	case VIDIOC_QUERYBUF:
		return querybuf(e, arg);
	case VIDIOC_QBUF:
		return qbuf(e, arg);
	case VIDIOC_DQBUF:
		return dqbuf(e, arg);
	case VIDIOC_S_SELECTION:
		return s_selection(e, arg);
	case VIDIOC_STREAMON:
	case VIDIOC_STREAMOFF: {
		if (*(int *)arg == V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE) {
			bool was = e->out_on_pending;
			e->out_on_pending = req == VIDIOC_STREAMON;
			if (req == VIDIOC_STREAMON || was)
				return 0; // the firmware starts with a frame queued (as Android's encoder does it)
		}
		int r = sys_ioctl(fd, req, arg);
		if (r < 0) {
			int err = errno;
			logf_("%s: %s", req == VIDIOC_STREAMON ? "STREAMON" : "STREAMOFF", strerror(err));
			errno = err;
		}
		// (the raw frames that were queued are nobody's again)
		for (uint32_t k = 0; r == 0 && req == VIDIOC_STREAMOFF && *(int *)arg == V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE && k < e->sp.n; k++)
			q1_spect_done(&e->sp, (int)k);
		return r;
	}
	}
	return sys_ioctl(fd, req, arg);
}

EXPORT void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off)
{
	struct enc *e = fd >= 0 ? find(fd) : NULL;
	if (e)
		return map_buf(e, addr, len, prot, flags, off);
	struct q1dec *d = fd >= 0 ? q1dec_find(fd) : NULL;
	if (d)
		return q1dec_mmap(d, addr, len, prot, flags, off);
	void *m = sys_mmap(addr, len, prot, flags, fd, off);
	// Steam's stream client reads a decoded frame through a private mapping of its dma-buf (a dup() of the fd it
	// queued), which ION refuses with EINVAL; read-only, a shared mapping is the same thing
	if (m == MAP_FAILED && errno == EINVAL && fd >= 0 && len && (flags & MAP_PRIVATE) && !(prot & PROT_WRITE))
		m = sys_mmap(addr, len, prot, (flags & ~MAP_PRIVATE) | MAP_SHARED, fd, off);
	return m;
}

EXPORT void *mmap64(void *addr, size_t len, int prot, int flags, int fd, off_t off)
	__attribute__((alias("mmap")));

int q1_sys_poll(struct pollfd *fds, unsigned long n, int timeout_ms)
{
	struct timespec ts = {.tv_sec = timeout_ms / 1000, .tv_nsec = (long)(timeout_ms % 1000) * 1000000};
	return (int)syscall(SYS_ppoll, fds, n, timeout_ms < 0 ? NULL : &ts, NULL, 0);
}

// poll() on the decoder alone: the wait for a stream's first frame (q1dec_poll). Every other poll() is libc's own
// (ppoll): a cancellation point, as the client expects. The raw system call (q1_sys_poll, kept for the library's
// own waits, some under its locks) cannot be cancelled: VLC stops its D-Bus thread with pthread_cancel while it waits
// in poll(), and with the library preloaded VLC never exited (2026-12-05: the thread stayed in poll, the main thread
// waited for it in the plugin's unload).
EXPORT int poll(struct pollfd *fds, nfds_t n, int timeout)
{
	struct q1dec *d = n == 1 && fds && fds[0].fd >= 0 ? q1dec_find(fds[0].fd) : NULL;
	if (d)
		return q1dec_poll(d, fds, timeout);
	// Steam waits 100 ms for a bitstream and gives the hardware encoder up for the whole stream when none came: with the
	// memory full, one wait on the GPU or the storage is longer (2 s measured, 2026-12-22)
	if (n == 1 && fds && fds[0].fd >= 0 && (fds[0].events & POLLIN) && timeout >= 50 && timeout < ENC_WAIT_MS &&
	    find(fds[0].fd))
		timeout = ENC_WAIT_MS;
	struct timespec ts = {.tv_sec = timeout / 1000, .tv_nsec = (long)(timeout % 1000) * 1000000};
	return ppoll(fds, n, timeout < 0 ? NULL : &ts, NULL);
}

// Steam's clock (quest1_encode_clock.h). libtier0 is not in the global scope: steamui.so brought it.
EXPORT uint64_t Plat_RelativeTicks(void)
{
	static uint64_t (*real)(void);
	static uint64_t hz;
	uint64_t (*f)(void) = __atomic_load_n(&real, __ATOMIC_ACQUIRE);
	if (!f) {
		void *t = dlopen("libtier0_s.so", RTLD_LAZY | RTLD_NOLOAD);
		uint64_t (*freq)(void) = NULL; // (a function, not a variable)
		*(void **)&freq = t ? dlsym(t, "Plat_RelativeTickFrequency") : NULL;
		*(void **)&f = t ? dlsym(t, "Plat_RelativeTicks") : NULL;
		if (!f || f == Plat_RelativeTicks) // (never seen: its callers need the library)
			return now_ns();
		__atomic_store_n(&hz, freq ? freq() : 0, __ATOMIC_RELAXED);
		__atomic_store_n(&real, f, __ATOMIC_RELEASE);
		logf_("Steam's clock goes through here: a late encode does not end the hardware encoder");
	}
	return q1_encode_read(&enc_clock, f(), __atomic_load_n(&hz, __ATOMIC_RELAXED));
}

// epoll on the decoder: a SOURCE_CHANGE for the client is an eventfd of ours in its set (quest1_vdec.c)
EXPORT int epoll_ctl(int epfd, int op, int fd, struct epoll_event *ev)
{
	int r = (int)syscall(SYS_epoll_ctl, epfd, op, fd, ev);
	struct q1dec *d = r == 0 && fd >= 0 ? q1dec_find(fd) : NULL;
	if (d)
		q1dec_epoll_ctl(d, epfd, op, ev);
	return r;
}

// When every event of a wake-up was one of the decoder's that says nothing to the client, the wait goes on: 0 is a
// timeout, and vrlink's decoder thread takes 0 from a wait with no timeout as a failure and stops (2026-11-11).
// The wait is libc's own, a cancellation point like poll() above.
EXPORT int epoll_pwait(int epfd, struct epoll_event *ev, int max, int timeout, const sigset_t *ss)
{
	static int (*real)(int, struct epoll_event *, int, int, const sigset_t *);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "epoll_pwait");
	struct timespec t0, t;
	if (timeout > 0)
		clock_gettime(CLOCK_MONOTONIC, &t0);
	for (int left = timeout;;) {
		int n = real ? real(epfd, ev, max, left, ss) : (int)syscall(SYS_epoll_pwait, epfd, ev, max, left, ss, _NSIG / 8);
		if (n <= 0)
			return n;
		n = q1dec_epoll_events(epfd, ev, n);
		if (n > 0 || timeout == 0)
			return n;
		if (timeout > 0) {
			clock_gettime(CLOCK_MONOTONIC, &t);
			left = timeout - (int)((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000);
			if (left <= 0)
				return 0;
		}
		usleep(1000); // (what it hid may be level-triggered and still there)
	}
}

EXPORT int epoll_wait(int epfd, struct epoll_event *ev, int max, int timeout)
{
	return epoll_pwait(epfd, ev, max, timeout, NULL);
}

EXPORT int close(int fd)
{
	struct enc *e = fd >= 0 ? find(fd) : NULL;
	struct q1dec *d = fd >= 0 && !e ? q1dec_find(fd) : NULL;
	if (d && q1dec_close_async(d, fd))
		return 0;
	if (d)
		q1dec_closing(d); // its thread must be off the fd before the number can be another file's
	// From the close on, the number can be another open of the same device on another thread (venus again: the same
	// rdev and inode, which find()'s check cannot tell apart): the entry is skipped from now, and goes after the close
	// (2026-12-12 review: it was still found under that number until forget()). q1dec_closing does it for a decoder.
	if (e)
		__atomic_store_n(&e->stale, true, __ATOMIC_RELEASE);
	int r = (int)syscall(SYS_close, fd);
	if (!e && !d)
		q1vr_fd_closed(fd); // (quest1_vrlink.c)
	if (e)
		forget(e); // after the driver let go of the buffers
	if (d)
		q1dec_forget(d);
	return r;
}
