// quest1_drv_video.so: a VA-API driver on the Quest 1's venus video decoder (H.264, VP9).
//
// VA-API is a stateless interface: the program parses the stream and hands the driver, for each picture, the
// parameters of its sequence and picture, and its slices. Venus (downstream msm_vidc) is a stateful decoder: it takes
// the bitstream itself. So this driver writes an H.264 bitstream back from what it gets: a sequence parameter set
// and a picture parameter set made from the picture's parameters (sent again only when they change), then the slices
// as they came (Chromium gives each slice NAL unit whole, from its header). It feeds that to the decoder through the
// mainline V4L2 stateful API of libquest1_v4l2.so (src/v4l2shim/quest1_vdec.c: venus behind the API FFmpeg's
// v4l2m2m decoders use), asking for the decoder's order (a frame out as soon as it is decoded), and copies each frame
// out into the surface the program targeted (matched by its timestamp). Surfaces are ION buffers in venus's layout
// (rows of 128 bytes, planes of 32 and 16 rows), exported as dma-bufs (vaExportSurfaceHandle) that the Vulkan layer
// imports (src/vklayer-steamvr/quest1_modifier.c). The copy keeps the two sides apart: venus keeps its references in
// its own buffers, the program reuses its surfaces as it likes. A 1080p frame is ~3 MB: ~1 ms of copy.
//
// What is lost in the round trip: the sequence's VUI (not needed to decode; the program reads colours from the real
// one), frame cropping (the program has the visible rectangle), and the parameters of pic_order_cnt_type 1 that VA
// does not carry (offset_for_ref_frame...): such streams are refused. The picture parameter set's default reference
// counts are taken from the picture's first slice: a slice that does not override them uses the defaults, so they
// are its counts; a picture that overrides them gets a new picture parameter set, which costs nothing.
//
// VP9 needs no writing back: VA hands each frame whole. Its frames that are not shown do (quest1_vp9.h).
//
// Video processing: only what Chromium does when it allocates surfaces (a blit that clears them): NV12 to NV12,
// scaled by nearest sample, on the CPU.
//
// The render node is the one libquest1_gbm.so makes up (src/vaapi/quest1_gbm.c); the driver never uses it.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <va/va.h>
#include <va/va_backend.h>
#include <va/va_dec_vp9.h>
#include <va/va_drmcommon.h>

#include "quest1_vp9.h"

#define EXPORT __attribute__((visibility("default")))
#define AL(x, a) (((x) + (a)-1) / (a) * (a))
#define LOG(...) fprintf(stderr, "quest1_vaapi: " __VA_ARGS__)
#define FOURCC_NV12 VA_FOURCC_NV12
#define DRM_NV12 0x3231564e // DRM_FORMAT_NV12
#define DRM_R8 0x20203852
#define DRM_GR88 0x38385247

// --- objects -------------------------------------------------------------------------------------------------------

enum { O_CONFIG = 1, O_CONTEXT, O_SURFACE, O_BUFFER, O_IMAGE };
#define MAXOBJ 4096

struct obj {
	int type;
};

struct config {
	struct obj o;
	VAProfile profile;
	VAEntrypoint entry;
};

struct surface {
	struct obj o;
	uint32_t w, h;            // as created
	uint32_t pitch[2], offset[2];
	size_t size;
	int fd;
	uint8_t *map;
	int status; // 0 idle, 1 being decoded
	bool error;
};

struct buffer {
	struct obj o;
	VABufferType type;
	uint32_t size, count; // element size, elements
	uint8_t *data;
	struct surface *derived; // an image's buffer: the surface's own memory
};

struct image {
	struct obj o;
	VAImage img;
	VASurfaceID derived_from; // VA_INVALID_ID: an image of its own
};

struct dec;
struct context {
	struct obj o;
	struct config cfg; // a copy: the app may destroy the config, and decode on
	uint32_t w, h;
	struct surface *target;
	// the picture being made
	VAPictureParameterBufferH264 pic;
	VADecPictureParameterBufferVP9 vp9;
	VAIQMatrixBufferH264 iq;
	bool have_pic, have_iq;
	VAProcPipelineParameterBuffer vpp;
	bool have_vpp;
	struct slice {
		VASliceParameterBufferH264 p;
	} *slices;
	uint32_t nslices, cap_slices;
	VASliceParameterBufferH264 *sp; // the slice parameters waiting for their data
	uint32_t nsp, cap_sp;
	uint8_t *bits; // the picture's slices, in the order they came
	size_t nbits, cap_bits;
	struct dec *dec;
};

struct drv {
	pthread_mutex_t lock;
	void *obj[MAXOBJ];
};

#define DRV(ctx) ((struct drv *)(ctx)->pDriverData)

static VAGenericID obj_add(struct drv *d, void *o, int type)
{
	((struct obj *)o)->type = type;
	pthread_mutex_lock(&d->lock);
	for (uint32_t i = 1; i < MAXOBJ; i++)
		if (!d->obj[i]) {
			d->obj[i] = o;
			pthread_mutex_unlock(&d->lock);
			return i;
		}
	pthread_mutex_unlock(&d->lock);
	return VA_INVALID_ID;
}

static void *obj_get(struct drv *d, VAGenericID id, int type)
{
	if (id == 0 || id >= MAXOBJ)
		return NULL;
	pthread_mutex_lock(&d->lock);
	struct obj *o = d->obj[id];
	pthread_mutex_unlock(&d->lock);
	return o && o->type == type ? o : NULL;
}

static void obj_del(struct drv *d, VAGenericID id)
{
	if (id && id < MAXOBJ) {
		pthread_mutex_lock(&d->lock);
		d->obj[id] = NULL;
		pthread_mutex_unlock(&d->lock);
	}
}

// --- ION -----------------------------------------------------------------------------------------------------------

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

static int ion_alloc(size_t len)
{
	static int ion = -2;
	if (ion == -2)
		ion = open("/dev/ion", O_RDONLY | O_CLOEXEC);
	struct ion_allocation_data a = {.len = len, .align = 4096, .heap_id_mask = 1u << ION_SYSTEM_HEAP_ID, .flags = 0};
	if (ion < 0 || ioctl(ion, ION_IOC_ALLOC, &a) < 0)
		return -1;
	struct ion_fd_data f = {.handle = a.handle};
	int r = ioctl(ion, ION_IOC_SHARE, &f);
	ioctl(ion, ION_IOC_FREE, &a.handle);
	return r < 0 ? -1 : f.fd;
}

//! venus's NV12 layout for a w x h picture (as libquest1_gbm.so's NV12 buffers)
static size_t nv12_layout(uint32_t w, uint32_t h, uint32_t pitch[2], uint32_t offset[2])
{
	uint32_t s = AL(w, 128), y = s * AL(h, 32), uv = s * AL((h + 1) / 2, 16);
	uint32_t extra = 8 * s > 16384 ? 8 * s : 16384;
	pitch[0] = pitch[1] = s;
	offset[0] = 0;
	offset[1] = y;
	return AL((size_t)y + uv + 4096 + extra, 4096);
}

static void surface_free(struct surface *s)
{
	if (s->map)
		munmap(s->map, s->size);
	if (s->fd >= 0)
		close(s->fd);
	free(s);
}

// --- the decoder: V4L2 through libquest1_v4l2.so --------------------------------------------------------------------

static struct {
	int (*ioctl)(int, unsigned long, ...);
	void *(*mmap)(void *, size_t, int, int, int, off_t);
	int (*close)(int);
	int (*poll)(struct pollfd *, nfds_t, int);
} v4l2;

static bool v4l2_load(void)
{
	static int done = 0;
	if (done)
		return done > 0;
	const char *env = getenv("QUEST1_V4L2_LIB");
	const char *paths[] = {env, "/usr/local/lib/libquest1_v4l2.so", "/run/host/usr/local/lib/libquest1_v4l2.so"};
	void *h = NULL;
	for (unsigned i = 0; i < 3 && !h; i++)
		if (paths[i])
			h = dlopen(paths[i], RTLD_NOW | RTLD_LOCAL);
	if (h) {
		*(void **)&v4l2.ioctl = dlsym(h, "ioctl");
		*(void **)&v4l2.mmap = dlsym(h, "mmap");
		*(void **)&v4l2.close = dlsym(h, "close");
		*(void **)&v4l2.poll = dlsym(h, "poll");
	}
	done = v4l2.ioctl && v4l2.mmap && v4l2.close && v4l2.poll ? 1 : -1;
	if (done < 0)
		LOG("libquest1_v4l2.so not found: no decoder\n");
	return done > 0;
}

#define NOUT 8
#define MAXCAP 32
#define OUT_SIZE (3u << 20)
// A PPS written back (make_pps) with its scaling lists: 6 of 16 and 2 of 64 entries of 17 bits at most, 476 bytes, a few
// more before them, and one emulation prevention byte for every two in the worst case.
#define RBSP_MAX 512
#define PPS_MAX (5 + RBSP_MAX * 3 / 2 + 2)
#define OUTT V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE
#define CAPT V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE

struct dec {
	int fd;
	pthread_mutex_t m; // the fd's ioctls and the state below
	pthread_cond_t cv;
	pthread_t thread;
	bool quit, out_on, cap_on;
	uint32_t codec;
	struct {
		uint8_t *map;
		size_t len;
		bool busy;
	} out[NOUT];
	struct {
		uint8_t *map;
		size_t len;
	} cap[MAXCAP];
	uint32_t ncap, cap_pitch, cap_lines, cap_w, cap_h;
	uint32_t seq;               // the timestamp of the next packet
	struct surface *pending[256]; // by timestamp
	uint8_t sps[64], pps[PPS_MAX]; // the last ones sent
	size_t nsps, npps;
	uint32_t frames, errors;
};

static int xioctl(struct dec *d, unsigned long req, void *arg)
{
	int r;
	do
		r = v4l2.ioctl(d->fd, req, arg);
	while (r < 0 && errno == EINTR);
	return r;
}

static void cap_teardown(struct dec *d)
{
	if (d->cap_on) {
		int t = CAPT;
		xioctl(d, VIDIOC_STREAMOFF, &t);
		d->cap_on = false;
	}
	for (uint32_t i = 0; i < d->ncap; i++)
		if (d->cap[i].map)
			munmap(d->cap[i].map, d->cap[i].len);
	memset(d->cap, 0, sizeof(d->cap));
	if (d->ncap) {
		struct v4l2_requestbuffers rb = {.count = 0, .type = CAPT, .memory = V4L2_MEMORY_MMAP};
		xioctl(d, VIDIOC_REQBUFS, &rb);
	}
	d->ncap = 0;
}

//! The frame buffers, at the decoder's size (after its SOURCE_CHANGE). Called with d->m held.
static bool cap_setup(struct dec *d)
{
	cap_teardown(d);
	struct v4l2_format f = {.type = CAPT};
	if (xioctl(d, VIDIOC_G_FMT, &f) < 0)
		return false;
	d->cap_w = f.fmt.pix_mp.width;
	d->cap_h = f.fmt.pix_mp.height; // venus's scanlines (quest1_vdec.c)
	d->cap_pitch = f.fmt.pix_mp.plane_fmt[0].bytesperline;
	d->cap_lines = f.fmt.pix_mp.height;
	struct v4l2_control c = {.id = V4L2_CID_MIN_BUFFERS_FOR_CAPTURE};
	uint32_t n = xioctl(d, VIDIOC_G_CTRL, &c) == 0 && c.value > 0 ? (uint32_t)c.value + 4 : 12;
	if (n > MAXCAP)
		n = MAXCAP;
	struct v4l2_requestbuffers rb = {.count = n, .type = CAPT, .memory = V4L2_MEMORY_MMAP};
	if (xioctl(d, VIDIOC_REQBUFS, &rb) < 0 || !rb.count)
		return false;
	d->ncap = rb.count;
	for (uint32_t i = 0; i < d->ncap; i++) {
		struct v4l2_plane pl[1] = {0};
		struct v4l2_buffer b = {.index = i, .type = CAPT, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = pl};
		if (xioctl(d, VIDIOC_QUERYBUF, &b) < 0)
			return false;
		void *m = v4l2.mmap(NULL, pl[0].length, PROT_READ | PROT_WRITE, MAP_SHARED, d->fd, pl[0].m.mem_offset);
		if (m == MAP_FAILED)
			return false;
		d->cap[i].map = m;
		d->cap[i].len = pl[0].length;
		if (xioctl(d, VIDIOC_QBUF, &b) < 0)
			return false;
	}
	int t = CAPT;
	if (xioctl(d, VIDIOC_STREAMON, &t) < 0)
		return false;
	d->cap_on = true;
	LOG("decoding %ux%u (rows of %u bytes, %u lines), %u frame buffers\n", d->cap_w, d->cap_h, d->cap_pitch, d->cap_lines,
	    d->ncap);
	return true;
}

//! VP9: the frame buffers are there before the first packet; an event that changes nothing leaves them.
static bool cap_same(struct dec *d)
{
	struct v4l2_format f = {.type = CAPT};
	return d->codec == V4L2_PIX_FMT_VP9 && d->cap_on && xioctl(d, VIDIOC_G_FMT, &f) == 0 &&
	       f.fmt.pix_mp.width == d->cap_w && f.fmt.pix_mp.height == d->cap_h &&
	       f.fmt.pix_mp.plane_fmt[0].bytesperline == d->cap_pitch;
}

static void copy_frame(struct dec *d, uint8_t *src, struct surface *s)
{
	uint32_t rows = s->h < d->cap_lines ? s->h : d->cap_lines;
	uint32_t w = s->w < d->cap_pitch ? s->w : d->cap_pitch;
	if (s->pitch[0] == d->cap_pitch && s->offset[1] == d->cap_pitch * d->cap_lines) {
		// the same layout: the planes whole
		memcpy(s->map, src, (size_t)d->cap_pitch * rows);
		memcpy(s->map + s->offset[1], src + (size_t)d->cap_pitch * d->cap_lines, (size_t)d->cap_pitch * ((rows + 1) / 2));
		return;
	}
	for (uint32_t y = 0; y < rows; y++)
		memcpy(s->map + s->offset[0] + (size_t)y * s->pitch[0], src + (size_t)y * d->cap_pitch, w);
	uint8_t *uv = src + (size_t)d->cap_pitch * d->cap_lines;
	for (uint32_t y = 0; y < (rows + 1) / 2; y++)
		memcpy(s->map + s->offset[1] + (size_t)y * s->pitch[1], uv + (size_t)y * d->cap_pitch, w);
}

static void *dec_thread(void *arg)
{
	struct dec *d = arg;
	while (!d->quit) {
		struct pollfd p = {.fd = d->fd, .events = POLLIN | POLLOUT | POLLPRI};
		int r = v4l2.poll(&p, 1, 100);
		if (r <= 0)
			continue;
		if (!(p.revents & p.events)) { // POLLERR alone, at once and again: a queue without buffers (no picture yet)
			usleep(5000);
			continue;
		}
		pthread_mutex_lock(&d->m);
		if (p.revents & POLLPRI) {
			struct v4l2_event ev;
			while (xioctl(d, VIDIOC_DQEVENT, &ev) == 0)
				if (ev.type == V4L2_EVENT_SOURCE_CHANGE && !cap_same(d) && !cap_setup(d))
					LOG("frame buffers: %s\n", strerror(errno));
		}
		if (p.revents & POLLOUT) {
			for (;;) {
				struct v4l2_plane pl[1] = {0};
				struct v4l2_buffer b = {.type = OUTT, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = pl};
				if (xioctl(d, VIDIOC_DQBUF, &b) < 0)
					break;
				if (b.index < NOUT)
					d->out[b.index].busy = false;
			}
			pthread_cond_broadcast(&d->cv);
		}
		if ((p.revents & POLLIN) && d->cap_on) {
			for (;;) {
				struct v4l2_plane pl[1] = {0};
				struct v4l2_buffer b = {.type = CAPT, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = pl};
				if (xioctl(d, VIDIOC_DQBUF, &b) < 0)
					break;
				uint32_t ts = (uint32_t)b.timestamp.tv_usec & 255;
				struct surface *s = d->pending[ts];
				if (s && b.index < d->ncap && pl[0].bytesused) {
					d->pending[ts] = NULL;
					copy_frame(d, d->cap[b.index].map, s);
					s->error = (b.flags & V4L2_BUF_FLAG_ERROR) != 0;
					s->status = 0;
					d->frames++;
				} else if (s && !pl[0].bytesused) {
					d->errors++;
				}
				xioctl(d, VIDIOC_QBUF, &b);
				pthread_cond_broadcast(&d->cv);
			}
		}
		pthread_mutex_unlock(&d->m);
	}
	return NULL;
}

//! The decoder's buffers, its device and itself: once its thread is gone, or before it is there (dec_open's errors).
static void dec_free(struct dec *d)
{
	cap_teardown(d);
	if (d->out_on) {
		int t = OUTT;
		xioctl(d, VIDIOC_STREAMOFF, &t);
	}
	for (uint32_t i = 0; i < NOUT; i++)
		if (d->out[i].map)
			munmap(d->out[i].map, d->out[i].len);
	v4l2.close(d->fd);
	free(d);
}

static void dec_close(struct dec *d)
{
	if (!d)
		return;
	d->quit = true;
	pthread_join(d->thread, NULL);
	LOG("decoder closed: %u frames, %u lost\n", d->frames, d->errors);
	dec_free(d);
}

static struct dec *dec_open(uint32_t w, uint32_t h, uint32_t codec)
{
	if (!v4l2_load())
		return NULL;
	struct dec *d = calloc(1, sizeof(*d));
	if (!d)
		return NULL;
	d->codec = codec;
	pthread_mutex_init(&d->m, NULL);
	pthread_cond_init(&d->cv, NULL);
	d->fd = open("/dev/video32", O_RDWR | O_NONBLOCK | O_CLOEXEC);
	struct v4l2_capability cap;
	if (d->fd < 0 || xioctl(d, VIDIOC_QUERYCAP, &cap) < 0) {
		LOG("no decoder: %s\n", strerror(errno));
		if (d->fd >= 0)
			close(d->fd);
		free(d);
		return NULL;
	}
	struct v4l2_format f = {.type = OUTT};
	f.fmt.pix_mp.pixelformat = codec;
	f.fmt.pix_mp.width = w;
	f.fmt.pix_mp.height = h;
	f.fmt.pix_mp.num_planes = 1;
	f.fmt.pix_mp.plane_fmt[0].sizeimage = OUT_SIZE;
	struct v4l2_format fc = {.type = CAPT};
	fc.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12;
	fc.fmt.pix_mp.width = w;
	fc.fmt.pix_mp.height = h;
	fc.fmt.pix_mp.num_planes = 1;
	struct v4l2_control order = {.id = V4L2_CID_MPEG_VIDEO_DEC_DISPLAY_DELAY_ENABLE, .value = 1};
	struct v4l2_requestbuffers rb = {.count = NOUT, .type = OUTT, .memory = V4L2_MEMORY_MMAP};
	struct v4l2_event_subscription sub = {.type = V4L2_EVENT_SOURCE_CHANGE};
	if (xioctl(d, VIDIOC_S_FMT, &f) == 0 && xioctl(d, VIDIOC_S_CTRL, &order) < 0) // each frame out once decoded
		LOG("decode order: %s (frames come in display order)\n", strerror(errno));
	if (xioctl(d, VIDIOC_S_FMT, &f) < 0 || xioctl(d, VIDIOC_S_FMT, &fc) < 0 || xioctl(d, VIDIOC_SUBSCRIBE_EVENT, &sub) < 0 ||
	    xioctl(d, VIDIOC_REQBUFS, &rb) < 0 || rb.count < 2) {
		LOG("decoder setup: %s\n", strerror(errno));
		v4l2.close(d->fd);
		free(d);
		return NULL;
	}
	for (uint32_t i = 0; i < rb.count && i < NOUT; i++) {
		struct v4l2_plane pl[1] = {0};
		struct v4l2_buffer b = {.index = i, .type = OUTT, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = pl};
		void *m = xioctl(d, VIDIOC_QUERYBUF, &b) == 0
		              ? v4l2.mmap(NULL, pl[0].length, PROT_READ | PROT_WRITE, MAP_SHARED, d->fd, pl[0].m.mem_offset)
		              : MAP_FAILED;
		if (m == MAP_FAILED) {
			LOG("packet buffers: %s\n", strerror(errno));
			dec_free(d);
			return NULL;
		}
		d->out[i].map = m;
		d->out[i].len = pl[0].length;
	}
	for (uint32_t i = rb.count; i < NOUT; i++)
		d->out[i].busy = true; // not there
	if (codec == V4L2_PIX_FMT_VP9 && !cap_setup(d)) { // the firmware's VP9 decoder wants them at its first key frame
		LOG("frame buffers: %s\n", strerror(errno));
		dec_free(d);
		return NULL;
	}
	if (pthread_create(&d->thread, NULL, dec_thread, d)) {
		dec_free(d);
		return NULL;
	}
	return d;
}

//! A packet (one picture) to the decoder; the surface is done when its frame comes out (NULL: a VP9 frame not shown).
static bool dec_queue(struct dec *d, const uint8_t *data, size_t len, struct surface *s)
{
	struct timespec dl;
	clock_gettime(CLOCK_REALTIME, &dl);
	dl.tv_sec += 1;
	pthread_mutex_lock(&d->m);
	int i = -1;
	for (;;) {
		for (int k = 0; k < NOUT && i < 0; k++)
			if (!d->out[k].busy)
				i = k;
		if (i >= 0 || pthread_cond_timedwait(&d->cv, &d->m, &dl) == ETIMEDOUT)
			break;
	}
	if (i < 0 || len > d->out[i].len) {
		pthread_mutex_unlock(&d->m);
		LOG("no packet buffer free (or a packet of %zu bytes)\n", len);
		return false;
	}
	memcpy(d->out[i].map, data, len);
	uint32_t ts = d->seq++ & 255;
	if (d->pending[ts]) // a frame that never came: let its waiter go
		d->pending[ts]->status = 0;
	d->pending[ts] = s;
	if (s) {
		s->status = 1;
		s->error = false;
	}
	struct v4l2_plane pl[1] = {{.bytesused = (uint32_t)len, .length = (uint32_t)d->out[i].len}};
	struct v4l2_buffer b = {.index = (uint32_t)i, .type = OUTT, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = pl};
	b.timestamp.tv_usec = ts;
	bool ok = xioctl(d, VIDIOC_QBUF, &b) == 0;
	if (ok) {
		d->out[i].busy = true;
		if (!d->out_on) {
			int t = OUTT;
			ok = xioctl(d, VIDIOC_STREAMON, &t) == 0;
			d->out_on = ok;
		}
	}
	if (!ok) {
		d->pending[ts] = NULL;
		if (s)
			s->status = 0;
		LOG("packet: %s\n", strerror(errno));
	}
	pthread_mutex_unlock(&d->m);
	return ok;
}

// --- H.264 parameter sets, written back ----------------------------------------------------------------------------

struct bw {
	uint8_t buf[RBSP_MAX];
	uint32_t bits;
};

static void put(struct bw *b, uint32_t v, int n)
{
	for (int i = n - 1; i >= 0; i--) {
		if (b->bits / 8 >= sizeof(b->buf))
			return;
		if ((v >> i) & 1)
			b->buf[b->bits / 8] |= (uint8_t)(0x80 >> (b->bits % 8));
		b->bits++;
	}
}

static void ue(struct bw *b, uint32_t v)
{
	uint32_t x = v + 1;
	int n = 0;
	while ((x >> n) > 1)
		n++;
	put(b, 0, n);
	put(b, x, n + 1);
}

static void se(struct bw *b, int32_t v) { ue(b, v <= 0 ? (uint32_t)(-2 * v) : (uint32_t)(2 * v - 1)); }

//! start code + NAL header + RBSP (with its trailing bits) with emulation prevention
static size_t nal(uint8_t *out, size_t max, uint8_t header, struct bw *b)
{
	put(b, 1, 1);
	while (b->bits % 8)
		put(b, 0, 1);
	size_t n = 0, zeros = 0;
	const uint8_t start[4] = {0, 0, 0, 1};
	memcpy(out, start, 4);
	out[4] = header;
	n = 5;
	for (uint32_t i = 0; i < b->bits / 8 && n + 2 < max; i++) {
		uint8_t c = b->buf[i];
		if (zeros >= 2 && c <= 3) {
			out[n++] = 3;
			zeros = 0;
		}
		out[n++] = c;
		zeros = c ? 0 : zeros + 1;
	}
	return n;
}

static const uint8_t zigzag4[16] = {0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15};
static const uint8_t zigzag8[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
                                    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                                    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
                                    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

static void scaling_list(struct bw *b, const uint8_t *raster, const uint8_t *zz, int n)
{
	int last = 8;
	for (int j = 0; j < n; j++) {
		int v = raster[zz[j]];
		int delta = v - last;
		if (delta > 127)
			delta -= 256;
		if (delta < -128)
			delta += 256;
		se(b, delta);
		last = v;
	}
}

static bool flat(const VAIQMatrixBufferH264 *iq)
{
	for (int i = 0; i < 6; i++)
		for (int j = 0; j < 16; j++)
			if (iq->ScalingList4x4[i][j] != 16)
				return false;
	for (int i = 0; i < 2; i++)
		for (int j = 0; j < 64; j++)
			if (iq->ScalingList8x8[i][j] != 16)
				return false;
	return true;
}

static size_t make_sps(const struct context *c, uint8_t *out, size_t max)
{
	const VAPictureParameterBufferH264 *p = &c->pic;
	struct bw b = {0};
	uint32_t profile = c->cfg.profile == VAProfileH264ConstrainedBaseline ? 66
	                   : c->cfg.profile == VAProfileH264Main             ? 77
	                                                                      : 100;
	put(&b, profile, 8);
	put(&b, profile == 66 ? 0x40 : 0, 8); // constraint_set1 for constrained baseline
	put(&b, 51, 8);                       // level 5.1
	ue(&b, 0);                            // seq_parameter_set_id
	if (profile == 100) {
		ue(&b, p->seq_fields.bits.chroma_format_idc);
		if (p->seq_fields.bits.chroma_format_idc == 3)
			put(&b, p->seq_fields.bits.residual_colour_transform_flag, 1);
		ue(&b, p->bit_depth_luma_minus8);
		ue(&b, p->bit_depth_chroma_minus8);
		put(&b, 0, 1); // qpprime_y_zero_transform_bypass_flag
		put(&b, 0, 1); // seq_scaling_matrix_present_flag (the picture's lists are in the PPS)
	}
	ue(&b, p->seq_fields.bits.log2_max_frame_num_minus4);
	ue(&b, p->seq_fields.bits.pic_order_cnt_type);
	if (p->seq_fields.bits.pic_order_cnt_type == 0)
		ue(&b, p->seq_fields.bits.log2_max_pic_order_cnt_lsb_minus4);
	else if (p->seq_fields.bits.pic_order_cnt_type == 1)
		return 0; // its cycle of offsets is not in VA's parameters
	ue(&b, p->num_ref_frames);
	put(&b, p->seq_fields.bits.gaps_in_frame_num_value_allowed_flag, 1);
	ue(&b, p->picture_width_in_mbs_minus1);
	uint32_t hmbs = p->picture_height_in_mbs_minus1 + 1;
	ue(&b, p->seq_fields.bits.frame_mbs_only_flag ? hmbs - 1 : hmbs / 2 - 1);
	put(&b, p->seq_fields.bits.frame_mbs_only_flag, 1);
	if (!p->seq_fields.bits.frame_mbs_only_flag)
		put(&b, p->seq_fields.bits.mb_adaptive_frame_field_flag, 1);
	put(&b, p->seq_fields.bits.direct_8x8_inference_flag, 1);
	put(&b, 0, 1); // frame_cropping_flag
	// VUI: only the bitstream restriction, so that venus keeps as few pictures as the stream references
	put(&b, 1, 1);
	put(&b, 0, 1); // aspect_ratio_info_present_flag
	put(&b, 0, 1); // overscan_info_present_flag
	put(&b, 0, 1); // video_signal_type_present_flag
	put(&b, 0, 1); // chroma_loc_info_present_flag
	put(&b, 0, 1); // timing_info_present_flag
	put(&b, 0, 1); // nal_hrd_parameters_present_flag
	put(&b, 0, 1); // vcl_hrd_parameters_present_flag
	put(&b, 0, 1); // pic_struct_present_flag
	put(&b, 1, 1); // bitstream_restriction_flag
	put(&b, 1, 1); // motion_vectors_over_pic_boundaries_flag
	ue(&b, 2);     // max_bytes_per_pic_denom
	ue(&b, 1);     // max_bits_per_mb_denom
	ue(&b, 16);    // log2_max_mv_length_horizontal
	ue(&b, 16);    // log2_max_mv_length_vertical
	uint32_t dpb = p->num_ref_frames ? p->num_ref_frames : 1;
	ue(&b, dpb); // max_num_reorder_frames
	ue(&b, dpb); // max_dec_frame_buffering
	return nal(out, max, 0x67, &b);
}

static size_t make_pps(const struct context *c, uint32_t pps_id, uint8_t *out, size_t max)
{
	const VAPictureParameterBufferH264 *p = &c->pic;
	const VASliceParameterBufferH264 *s = &c->slices[0].p;
	struct bw b = {0};
	ue(&b, pps_id);
	ue(&b, 0); // seq_parameter_set_id
	put(&b, p->pic_fields.bits.entropy_coding_mode_flag, 1);
	put(&b, p->pic_fields.bits.pic_order_present_flag, 1);
	ue(&b, 0); // num_slice_groups_minus1: slice groups (baseline's FMO) are not in VA 1.x's parameters
	ue(&b, s->num_ref_idx_l0_active_minus1);
	ue(&b, s->num_ref_idx_l1_active_minus1);
	put(&b, p->pic_fields.bits.weighted_pred_flag, 1);
	put(&b, p->pic_fields.bits.weighted_bipred_idc, 2);
	se(&b, p->pic_init_qp_minus26);
	se(&b, p->pic_init_qs_minus26);
	se(&b, p->chroma_qp_index_offset);
	put(&b, p->pic_fields.bits.deblocking_filter_control_present_flag, 1);
	put(&b, p->pic_fields.bits.constrained_intra_pred_flag, 1);
	put(&b, p->pic_fields.bits.redundant_pic_cnt_present_flag, 1);
	bool lists = c->have_iq && !flat(&c->iq);
	if (c->cfg.profile == VAProfileH264High || lists || p->second_chroma_qp_index_offset != p->chroma_qp_index_offset) {
		put(&b, p->pic_fields.bits.transform_8x8_mode_flag, 1);
		put(&b, lists, 1);
		if (lists) {
			for (int i = 0; i < 6; i++) {
				put(&b, 1, 1);
				scaling_list(&b, c->iq.ScalingList4x4[i], zigzag4, 16);
			}
			if (p->pic_fields.bits.transform_8x8_mode_flag)
				for (int i = 0; i < 2; i++) {
					put(&b, 1, 1);
					scaling_list(&b, c->iq.ScalingList8x8[i], zigzag8, 64);
				}
		}
		se(&b, p->second_chroma_qp_index_offset);
	}
	return nal(out, max, 0x68, &b);
}

//! pic_parameter_set_id from a slice NAL unit (header byte, then first_mb_in_slice, slice_type, pps id).
static uint32_t slice_pps_id(const uint8_t *nalu, size_t len)
{
	uint32_t bit = 8, words[3] = {0};
	for (int k = 0; k < 3; k++) {
		int zeros = 0;
		while (bit < len * 8 && !((nalu[bit / 8] >> (7 - bit % 8)) & 1)) {
			zeros++;
			bit++;
		}
		bit++;
		uint32_t v = 0;
		for (int i = 0; i < zeros && bit < len * 8; i++, bit++)
			v = v << 1 | ((nalu[bit / 8] >> (7 - bit % 8)) & 1);
		words[k] = (1u << zeros) - 1 + v;
	}
	return words[2];
}

// --- VA entry points -----------------------------------------------------------------------------------------------

static const VAProfile profiles[] = {VAProfileH264ConstrainedBaseline, VAProfileH264Main, VAProfileH264High,
                                     VAProfileVP9Profile0, VAProfileNone};

static VAStatus QueryConfigProfiles(VADriverContextP ctx, VAProfile *list, int *n)
{
	int k = 0;
	for (unsigned i = 0; i < sizeof(profiles) / sizeof(profiles[0]); i++)
		list[k++] = profiles[i];
	*n = k;
	return VA_STATUS_SUCCESS;
}

static VAStatus QueryConfigEntrypoints(VADriverContextP ctx, VAProfile p, VAEntrypoint *list, int *n)
{
	*n = 0;
	if (p == VAProfileNone)
		list[(*n)++] = VAEntrypointVideoProc;
	else if (p == VAProfileH264ConstrainedBaseline || p == VAProfileH264Main || p == VAProfileH264High ||
	         p == VAProfileVP9Profile0)
		list[(*n)++] = VAEntrypointVLD;
	else
		return VA_STATUS_ERROR_UNSUPPORTED_PROFILE;
	return VA_STATUS_SUCCESS;
}

static bool supported(VAProfile p, VAEntrypoint e)
{
	return (p == VAProfileNone && e == VAEntrypointVideoProc) ||
	       ((p == VAProfileH264ConstrainedBaseline || p == VAProfileH264Main || p == VAProfileH264High ||
	         p == VAProfileVP9Profile0) &&
	        e == VAEntrypointVLD);
}

static VAStatus GetConfigAttributes(VADriverContextP ctx, VAProfile p, VAEntrypoint e, VAConfigAttrib *a, int n)
{
	if (!supported(p, e))
		return VA_STATUS_ERROR_UNSUPPORTED_ENTRYPOINT;
	for (int i = 0; i < n; i++)
		a[i].value = a[i].type == VAConfigAttribRTFormat ? VA_RT_FORMAT_YUV420 : VA_ATTRIB_NOT_SUPPORTED;
	return VA_STATUS_SUCCESS;
}

static VAStatus CreateConfig(VADriverContextP ctx, VAProfile p, VAEntrypoint e, VAConfigAttrib *a, int n, VAConfigID *id)
{
	if (!supported(p, e))
		return VA_STATUS_ERROR_UNSUPPORTED_ENTRYPOINT;
	for (int i = 0; i < n; i++)
		if (a[i].type == VAConfigAttribRTFormat && !(a[i].value & VA_RT_FORMAT_YUV420))
			return VA_STATUS_ERROR_UNSUPPORTED_RT_FORMAT;
	struct config *c = calloc(1, sizeof(*c));
	if (!c)
		return VA_STATUS_ERROR_ALLOCATION_FAILED;
	c->profile = p;
	c->entry = e;
	*id = obj_add(DRV(ctx), c, O_CONFIG);
	if (*id == VA_INVALID_ID) {
		free(c);
		return VA_STATUS_ERROR_ALLOCATION_FAILED;
	}
	return VA_STATUS_SUCCESS;
}

static VAStatus DestroyConfig(VADriverContextP ctx, VAConfigID id)
{
	struct config *c = obj_get(DRV(ctx), id, O_CONFIG);
	if (!c)
		return VA_STATUS_ERROR_INVALID_CONFIG;
	obj_del(DRV(ctx), id);
	free(c);
	return VA_STATUS_SUCCESS;
}

static VAStatus QueryConfigAttributes(VADriverContextP ctx, VAConfigID id, VAProfile *p, VAEntrypoint *e,
                                      VAConfigAttrib *a, int *n)
{
	struct config *c = obj_get(DRV(ctx), id, O_CONFIG);
	if (!c)
		return VA_STATUS_ERROR_INVALID_CONFIG;
	*p = c->profile;
	*e = c->entry;
	a[0].type = VAConfigAttribRTFormat;
	a[0].value = VA_RT_FORMAT_YUV420;
	*n = 1;
	return VA_STATUS_SUCCESS;
}

static VAStatus QuerySurfaceAttributes(VADriverContextP ctx, VAConfigID id, VASurfaceAttrib *a, unsigned int *n)
{
	VASurfaceAttrib list[] = {
	    {VASurfaceAttribPixelFormat, VA_SURFACE_ATTRIB_GETTABLE | VA_SURFACE_ATTRIB_SETTABLE,
	     {VAGenericValueTypeInteger, {.i = FOURCC_NV12}}},
	    {VASurfaceAttribMinWidth, VA_SURFACE_ATTRIB_GETTABLE, {VAGenericValueTypeInteger, {.i = 16}}},
	    {VASurfaceAttribMinHeight, VA_SURFACE_ATTRIB_GETTABLE, {VAGenericValueTypeInteger, {.i = 16}}},
	    {VASurfaceAttribMaxWidth, VA_SURFACE_ATTRIB_GETTABLE, {VAGenericValueTypeInteger, {.i = 4096}}},
	    {VASurfaceAttribMaxHeight, VA_SURFACE_ATTRIB_GETTABLE, {VAGenericValueTypeInteger, {.i = 4096}}},
	    {VASurfaceAttribMemoryType, VA_SURFACE_ATTRIB_GETTABLE | VA_SURFACE_ATTRIB_SETTABLE,
	     {VAGenericValueTypeInteger,
	      {.i = VA_SURFACE_ATTRIB_MEM_TYPE_VA | VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME | VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2}}},
	    {VASurfaceAttribExternalBufferDescriptor, VA_SURFACE_ATTRIB_SETTABLE, {VAGenericValueTypePointer, {.p = NULL}}},
	    {VASurfaceAttribUsageHint, VA_SURFACE_ATTRIB_SETTABLE, {VAGenericValueTypeInteger, {.i = 0}}},
	};
	unsigned k = sizeof(list) / sizeof(list[0]);
	if (!obj_get(DRV(ctx), id, O_CONFIG))
		return VA_STATUS_ERROR_INVALID_CONFIG;
	if (!a) {
		*n = k;
		return VA_STATUS_SUCCESS;
	}
	if (*n < k) {
		*n = k;
		return VA_STATUS_ERROR_MAX_NUM_EXCEEDED;
	}
	memcpy(a, list, sizeof(list));
	*n = k;
	return VA_STATUS_SUCCESS;
}

//! A surface of ours, or one around a dma-buf the program brings (DRM_PRIME / DRM_PRIME_2).
static struct surface *surface_new(uint32_t w, uint32_t h, const VASurfaceAttrib *attr, unsigned nattr, unsigned index)
{
	struct surface *s = calloc(1, sizeof(*s));
	if (!s)
		return NULL;
	s->w = w;
	s->h = h;
	s->fd = -1;
	int memtype = VA_SURFACE_ATTRIB_MEM_TYPE_VA;
	void *desc = NULL;
	for (unsigned i = 0; i < nattr; i++) {
		if (attr[i].type == VASurfaceAttribMemoryType)
			memtype = attr[i].value.value.i;
		else if (attr[i].type == VASurfaceAttribExternalBufferDescriptor)
			desc = attr[i].value.value.p;
		else if (attr[i].type == VASurfaceAttribPixelFormat && attr[i].value.value.i != FOURCC_NV12) {
			free(s);
			return NULL;
		}
	}
	if (memtype == VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2 && desc) {
		const VADRMPRIMESurfaceDescriptor *d = desc;
		if (d->fourcc != FOURCC_NV12 || d->num_objects != 1) {
			free(s);
			return NULL;
		}
		s->fd = fcntl(d->objects[0].fd, F_DUPFD_CLOEXEC, 0);
		s->size = d->objects[0].size;
		uint32_t p = 0;
		for (uint32_t l = 0; l < d->num_layers && p < 2; l++)
			for (uint32_t q = 0; q < d->layers[l].num_planes && p < 2; q++, p++) {
				s->pitch[p] = d->layers[l].pitch[q];
				s->offset[p] = d->layers[l].offset[q];
			}
	} else if (memtype == VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME && desc) {
		const VASurfaceAttribExternalBuffers *e = desc;
		if (e->pixel_format != FOURCC_NV12 || index >= e->num_buffers) {
			free(s);
			return NULL;
		}
		s->fd = fcntl((int)e->buffers[index], F_DUPFD_CLOEXEC, 0);
		s->size = e->data_size;
		s->pitch[0] = e->pitches[0];
		s->pitch[1] = e->pitches[1];
		s->offset[0] = e->offsets[0];
		s->offset[1] = e->offsets[1];
	} else {
		s->size = nv12_layout(w, h, s->pitch, s->offset);
		s->fd = ion_alloc(s->size);
	}
	if (s->fd < 0) {
		free(s);
		return NULL;
	}
	if (!s->size) {
		off_t end = lseek(s->fd, 0, SEEK_END);
		s->size = end > 0 ? (size_t)end : 0;
	}
	s->map = mmap(NULL, s->size, PROT_READ | PROT_WRITE, MAP_SHARED, s->fd, 0);
	if (s->map == MAP_FAILED) {
		s->map = NULL;
		surface_free(s);
		return NULL;
	}
	return s;
}

static VAStatus DestroySurfaces(VADriverContextP ctx, VASurfaceID *ids, int n);

static VAStatus CreateSurfaces2(VADriverContextP ctx, unsigned int format, unsigned int w, unsigned int h,
                                VASurfaceID *ids, unsigned int n, VASurfaceAttrib *attr, unsigned int nattr)
{
	if (format != VA_RT_FORMAT_YUV420)
		return VA_STATUS_ERROR_UNSUPPORTED_RT_FORMAT;
	for (unsigned i = 0; i < n; i++) {
		struct surface *s = surface_new(w, h, attr, nattr, i);
		ids[i] = s ? obj_add(DRV(ctx), s, O_SURFACE) : VA_INVALID_ID;
		if (ids[i] == VA_INVALID_ID) {
			LOG("surface %ux%u: no memory\n", w, h);
			if (s)
				surface_free(s);
			DestroySurfaces(ctx, ids, (int)i); // the caller gets none of them: nobody else can
			return VA_STATUS_ERROR_ALLOCATION_FAILED;
		}
	}
	return VA_STATUS_SUCCESS;
}

static VAStatus CreateSurfaces(VADriverContextP ctx, int w, int h, int format, int n, VASurfaceID *ids)
{
	return CreateSurfaces2(ctx, (unsigned)format, (unsigned)w, (unsigned)h, ids, (unsigned)n, NULL, 0);
}

//! No decoder writes to this surface any more: its frame, when it comes (or never did), is for nobody.
static void dec_forget(struct drv *drv, struct surface *s)
{
	pthread_mutex_lock(&drv->lock); // its contexts, and so their decoders, stay
	for (uint32_t i = 1; i < MAXOBJ; i++) {
		struct context *x = drv->obj[i];
		if (!x || x->o.type != O_CONTEXT)
			continue;
		if (x->target == s)
			x->target = NULL;
		if (!x->dec)
			continue;
		pthread_mutex_lock(&x->dec->m);
		for (int t = 0; t < 256; t++)
			if (x->dec->pending[t] == s)
				x->dec->pending[t] = NULL;
		pthread_mutex_unlock(&x->dec->m);
	}
	pthread_mutex_unlock(&drv->lock);
}

static VAStatus DestroySurfaces(VADriverContextP ctx, VASurfaceID *ids, int n)
{
	for (int i = 0; i < n; i++) {
		struct surface *s = obj_get(DRV(ctx), ids[i], O_SURFACE);
		if (!s)
			continue;
		obj_del(DRV(ctx), ids[i]);
		dec_forget(DRV(ctx), s);
		surface_free(s);
	}
	return VA_STATUS_SUCCESS;
}

static VAStatus CreateContext(VADriverContextP ctx, VAConfigID cfg, int w, int h, int flag, VASurfaceID *rts, int n,
                              VAContextID *id)
{
	struct config *c = obj_get(DRV(ctx), cfg, O_CONFIG);
	if (!c)
		return VA_STATUS_ERROR_INVALID_CONFIG;
	struct context *x = calloc(1, sizeof(*x));
	if (!x)
		return VA_STATUS_ERROR_ALLOCATION_FAILED;
	x->cfg = *c;
	x->w = (uint32_t)w;
	x->h = (uint32_t)h;
	if (c->entry == VAEntrypointVLD) {
		x->dec = dec_open(x->w, x->h, c->profile == VAProfileVP9Profile0 ? V4L2_PIX_FMT_VP9 : V4L2_PIX_FMT_H264);
		if (!x->dec) {
			free(x);
			return VA_STATUS_ERROR_HW_BUSY;
		}
	}
	*id = obj_add(DRV(ctx), x, O_CONTEXT);
	if (*id == VA_INVALID_ID) {
		dec_close(x->dec);
		free(x);
		return VA_STATUS_ERROR_ALLOCATION_FAILED;
	}
	return VA_STATUS_SUCCESS;
}

static VAStatus DestroyContext(VADriverContextP ctx, VAContextID id)
{
	struct context *x = obj_get(DRV(ctx), id, O_CONTEXT);
	if (!x)
		return VA_STATUS_ERROR_INVALID_CONTEXT;
	obj_del(DRV(ctx), id);
	dec_close(x->dec);
	free(x->slices);
	free(x->sp);
	free(x->bits);
	free(x);
	return VA_STATUS_SUCCESS;
}

static VAStatus CreateBuffer(VADriverContextP ctx, VAContextID cid, VABufferType type, unsigned int size,
                             unsigned int count, void *data, VABufferID *id)
{
	struct buffer *b = calloc(1, sizeof(*b));
	if (!b)
		return VA_STATUS_ERROR_ALLOCATION_FAILED;
	b->type = type;
	b->size = size;
	b->count = count;
	size_t bytes = (size_t)size * count;
	b->data = malloc(bytes ? bytes : 1);
	if (!b->data) {
		free(b);
		return VA_STATUS_ERROR_ALLOCATION_FAILED;
	}
	if (data)
		memcpy(b->data, data, (size_t)size * count);
	*id = obj_add(DRV(ctx), b, O_BUFFER);
	if (*id == VA_INVALID_ID) {
		free(b->data);
		free(b);
		return VA_STATUS_ERROR_ALLOCATION_FAILED;
	}
	return VA_STATUS_SUCCESS;
}

static VAStatus BufferSetNumElements(VADriverContextP ctx, VABufferID id, unsigned int n)
{
	struct buffer *b = obj_get(DRV(ctx), id, O_BUFFER);
	if (!b)
		return VA_STATUS_ERROR_INVALID_BUFFER;
	if (n > b->count)
		return VA_STATUS_ERROR_INVALID_PARAMETER;
	b->count = n;
	return VA_STATUS_SUCCESS;
}

static VAStatus MapBuffer(VADriverContextP ctx, VABufferID id, void **p)
{
	struct buffer *b = obj_get(DRV(ctx), id, O_BUFFER);
	if (!b)
		return VA_STATUS_ERROR_INVALID_BUFFER;
	*p = b->derived ? (void *)b->derived->map : b->data;
	return VA_STATUS_SUCCESS;
}

static VAStatus UnmapBuffer(VADriverContextP ctx, VABufferID id)
{
	return obj_get(DRV(ctx), id, O_BUFFER) ? VA_STATUS_SUCCESS : VA_STATUS_ERROR_INVALID_BUFFER;
}

static VAStatus DestroyBuffer(VADriverContextP ctx, VABufferID id)
{
	struct buffer *b = obj_get(DRV(ctx), id, O_BUFFER);
	if (!b)
		return VA_STATUS_ERROR_INVALID_BUFFER;
	obj_del(DRV(ctx), id);
	free(b->data);
	free(b);
	return VA_STATUS_SUCCESS;
}

static VAStatus BufferInfo(VADriverContextP ctx, VABufferID id, VABufferType *type, unsigned int *size,
                           unsigned int *count)
{
	struct buffer *b = obj_get(DRV(ctx), id, O_BUFFER);
	if (!b)
		return VA_STATUS_ERROR_INVALID_BUFFER;
	*type = b->type;
	*size = b->size;
	*count = b->count;
	return VA_STATUS_SUCCESS;
}

static VAStatus BeginPicture(VADriverContextP ctx, VAContextID cid, VASurfaceID sid)
{
	struct context *x = obj_get(DRV(ctx), cid, O_CONTEXT);
	struct surface *s = obj_get(DRV(ctx), sid, O_SURFACE);
	if (!x)
		return VA_STATUS_ERROR_INVALID_CONTEXT;
	if (!s)
		return VA_STATUS_ERROR_INVALID_SURFACE;
	x->target = s;
	x->have_pic = x->have_vpp = false;
	x->nslices = 0;
	x->nsp = 0;
	x->nbits = 0;
	return VA_STATUS_SUCCESS;
}

static bool grow(void **p, uint32_t *cap, size_t need, size_t elem)
{
	if (need <= *cap)
		return true;
	size_t n = *cap ? *cap : 16;
	while (n < need)
		n *= 2;
	void *q = realloc(*p, n * elem);
	if (!q)
		return false;
	*p = q;
	*cap = (uint32_t)n;
	return true;
}

static VAStatus RenderPicture(VADriverContextP ctx, VAContextID cid, VABufferID *ids, int n)
{
	struct context *x = obj_get(DRV(ctx), cid, O_CONTEXT);
	if (!x)
		return VA_STATUS_ERROR_INVALID_CONTEXT;
	for (int i = 0; i < n; i++) {
		struct buffer *b = obj_get(DRV(ctx), ids[i], O_BUFFER);
		if (!b)
			return VA_STATUS_ERROR_INVALID_BUFFER;
		switch (b->type) {
		case VAPictureParameterBufferType:
			if (x->cfg.profile == VAProfileVP9Profile0) {
				if (b->size >= sizeof(x->vp9)) {
					memcpy(&x->vp9, b->data, sizeof(x->vp9));
					x->have_pic = true;
				}
			} else if (x->cfg.entry == VAEntrypointVLD && b->size >= sizeof(x->pic)) {
				memcpy(&x->pic, b->data, sizeof(x->pic));
				x->have_pic = true;
			}
			break;
		case VAIQMatrixBufferType:
			if (b->size >= sizeof(x->iq)) {
				memcpy(&x->iq, b->data, sizeof(x->iq));
				x->have_iq = true;
			}
			break;
		case VAProcPipelineParameterBufferType:
			if (b->size >= sizeof(x->vpp)) {
				memcpy(&x->vpp, b->data, sizeof(x->vpp));
				x->have_vpp = true;
			}
			break;
		case VASliceParameterBufferType:
			if (x->cfg.profile == VAProfileVP9Profile0)
				break; // one slice, the whole frame
			if (b->size < sizeof(VASliceParameterBufferH264) || !grow((void **)&x->sp, &x->cap_sp, b->count, sizeof(*x->sp)))
				return VA_STATUS_ERROR_ALLOCATION_FAILED;
			for (uint32_t k = 0; k < b->count; k++)
				memcpy(&x->sp[k], b->data + (size_t)k * b->size, sizeof(*x->sp));
			x->nsp = b->count;
			break;
		case VASliceDataBufferType: {
			if (x->cfg.profile == VAProfileVP9Profile0) {
				size_t len = (size_t)b->size * b->count;
				uint32_t capb = (uint32_t)x->cap_bits;
				if (!grow((void **)&x->bits, &capb, len, 1))
					return VA_STATUS_ERROR_ALLOCATION_FAILED;
				x->cap_bits = capb;
				memcpy(x->bits, b->data, len);
				x->nbits = len;
				break;
			}
			// the slices of the parameters just before, each from its offset in this data
			for (uint32_t k = 0; k < x->nsp; k++) {
				const VASliceParameterBufferH264 *sp = &x->sp[k];
				size_t off = sp->slice_data_offset, len = sp->slice_data_size;
				if (off + len > (size_t)b->size * b->count)
					return VA_STATUS_ERROR_INVALID_PARAMETER;
				uint32_t capb = (uint32_t)x->cap_bits;
				if (!grow((void **)&x->slices, &x->cap_slices, x->nslices + 1, sizeof(*x->slices)) ||
				    !grow((void **)&x->bits, &capb, x->nbits + len + 4, 1))
					return VA_STATUS_ERROR_ALLOCATION_FAILED;
				x->cap_bits = capb;
				x->slices[x->nslices++].p = *sp;
				static const uint8_t start[4] = {0, 0, 0, 1};
				memcpy(x->bits + x->nbits, start, 4);
				memcpy(x->bits + x->nbits + 4, b->data + off, len);
				x->nbits += len + 4;
			}
			x->nsp = 0;
			break;
		}
		default:
			break;
		}
	}
	return VA_STATUS_SUCCESS;
}

//! Video processing: the source's region into the target's, nearest sample (NV12 both).
static void vpp_blit(struct drv *drv, struct context *x)
{
	struct surface *src = obj_get(drv, x->vpp.surface, O_SURFACE), *dst = x->target;
	if (!src || !dst)
		return;
	VARectangle sr = x->vpp.surface_region ? *x->vpp.surface_region : (VARectangle){0, 0, (uint16_t)src->w, (uint16_t)src->h};
	VARectangle dr = x->vpp.output_region ? *x->vpp.output_region : (VARectangle){0, 0, (uint16_t)dst->w, (uint16_t)dst->h};
	if (!sr.width || !sr.height || !dr.width || !dr.height)
		return;
	for (uint32_t y = 0; y < dr.height && dr.y + y < dst->h; y++) {
		uint32_t sy = sr.y + y * sr.height / dr.height;
		uint8_t *o = dst->map + dst->offset[0] + (size_t)(dr.y + y) * dst->pitch[0] + dr.x;
		const uint8_t *i = src->map + src->offset[0] + (size_t)sy * src->pitch[0];
		for (uint32_t xx = 0; xx < dr.width && dr.x + xx < dst->w; xx++)
			o[xx] = i[sr.x + xx * sr.width / dr.width];
	}
	for (uint32_t y = 0; y < dr.height / 2 && dr.y / 2 + y < (dst->h + 1) / 2; y++) {
		uint32_t sy = sr.y / 2 + y * sr.height / dr.height;
		uint8_t *o = dst->map + dst->offset[1] + (size_t)(dr.y / 2 + y) * dst->pitch[1] + (dr.x & ~1u);
		const uint8_t *i = src->map + src->offset[1] + (size_t)sy * src->pitch[1];
		for (uint32_t xx = 0; xx < dr.width / 2 && (dr.x & ~1u) + 2 * xx + 1 < dst->w; xx++) {
			uint32_t sx = (sr.x & ~1u) + 2 * (xx * sr.width / dr.width);
			o[2 * xx] = i[sx];
			o[2 * xx + 1] = i[sx + 1];
		}
	}
}

static VAStatus vp9_end(struct context *x)
{
	struct surface *s = x->target;
	x->target = NULL;
	if (!x->have_pic || !x->nbits)
		return VA_STATUS_ERROR_INVALID_PARAMETER;
	uint8_t refresh;
	bool shown;
	if (!q1vp9_header(x->bits, x->nbits, &shown, &refresh))
		return VA_STATUS_ERROR_DECODING_ERROR;
	if (shown)
		return dec_queue(x->dec, x->bits, x->nbits, s) ? VA_STATUS_SUCCESS : VA_STATUS_ERROR_DECODING_ERROR;
	if (!dec_queue(x->dec, x->bits, x->nbits, NULL))
		return VA_STATUS_ERROR_DECODING_ERROR;
	uint8_t show;
	if (q1vp9_show_existing(refresh, &show)) // no slot keeps it: nobody can ever show it
		return dec_queue(x->dec, &show, 1, s) ? VA_STATUS_SUCCESS : VA_STATUS_ERROR_DECODING_ERROR;
	return VA_STATUS_SUCCESS;
}

static VAStatus EndPicture(VADriverContextP ctx, VAContextID cid)
{
	struct context *x = obj_get(DRV(ctx), cid, O_CONTEXT);
	if (!x || !x->target)
		return VA_STATUS_ERROR_INVALID_CONTEXT;
	if (x->cfg.entry == VAEntrypointVideoProc) {
		if (x->have_vpp)
			vpp_blit(DRV(ctx), x);
		x->target = NULL;
		return VA_STATUS_SUCCESS;
	}
	if (x->cfg.profile == VAProfileVP9Profile0)
		return vp9_end(x);
	if (!x->have_pic || !x->nslices) {
		x->target = NULL;
		return VA_STATUS_ERROR_INVALID_PARAMETER;
	}
	// the parameter sets, when they changed, then the slices
	uint8_t sps[64], pps[PPS_MAX];
	size_t nsps = make_sps(x, sps, sizeof(sps));
	uint32_t pps_id = x->nbits > 5 ? slice_pps_id(x->bits + 4, x->nbits - 4) : 0;
	size_t npps = make_pps(x, pps_id, pps, sizeof(pps));
	if (!nsps || !npps) {
		static int logged;
		if (!logged++)
			LOG("a stream this driver cannot write back (pic_order_cnt_type 1 or slice groups)\n");
		x->target = NULL;
		return VA_STATUS_ERROR_DECODING_ERROR;
	}
	struct dec *d = x->dec;
	bool new_sps = nsps != d->nsps || memcmp(sps, d->sps, nsps);
	bool new_pps = new_sps || npps != d->npps || memcmp(pps, d->pps, npps);
	size_t total = (new_sps ? nsps : 0) + (new_pps ? npps : 0) + x->nbits;
	uint8_t *pkt = malloc(total);
	if (!pkt)
		return VA_STATUS_ERROR_ALLOCATION_FAILED;
	size_t k = 0;
	if (new_sps) {
		memcpy(pkt, sps, nsps);
		k += nsps;
	}
	if (new_pps) {
		memcpy(pkt + k, pps, npps);
		k += npps;
	}
	memcpy(pkt + k, x->bits, x->nbits);
	bool ok = dec_queue(d, pkt, total, x->target);
	free(pkt);
	if (ok) {
		if (new_sps) {
			memcpy(d->sps, sps, nsps);
			d->nsps = nsps;
		}
		if (new_pps) {
			memcpy(d->pps, pps, npps);
			d->npps = npps;
		}
	}
	x->target = NULL;
	return ok ? VA_STATUS_SUCCESS : VA_STATUS_ERROR_DECODING_ERROR;
}

//! The decoder of a surface being decoded (looked up among the contexts).
static struct dec *dec_of(struct drv *drv, struct surface *s)
{
	struct dec *found = NULL;
	pthread_mutex_lock(&drv->lock);
	for (uint32_t i = 1; i < MAXOBJ && !found; i++) {
		struct context *x = drv->obj[i];
		if (x && x->o.type == O_CONTEXT && x->dec)
			for (int t = 0; t < 256 && !found; t++)
				if (x->dec->pending[t] == s)
					found = x->dec;
	}
	pthread_mutex_unlock(&drv->lock);
	return found;
}

static VAStatus SyncSurface2(VADriverContextP ctx, VASurfaceID id, uint64_t timeout_ns)
{
	struct surface *s = obj_get(DRV(ctx), id, O_SURFACE);
	if (!s)
		return VA_STATUS_ERROR_INVALID_SURFACE;
	if (!s->status)
		return VA_STATUS_SUCCESS;
	struct dec *d = dec_of(DRV(ctx), s);
	if (!d) {
		s->status = 0;
		return VA_STATUS_SUCCESS;
	}
	uint64_t ns = timeout_ns == VA_TIMEOUT_INFINITE || timeout_ns > 1000000000ull ? 1000000000ull : timeout_ns;
	struct timespec dl;
	clock_gettime(CLOCK_REALTIME, &dl);
	dl.tv_sec += (time_t)(ns / 1000000000ull);
	dl.tv_nsec += (long)(ns % 1000000000ull);
	if (dl.tv_nsec >= 1000000000) {
		dl.tv_sec++;
		dl.tv_nsec -= 1000000000;
	}
	pthread_mutex_lock(&d->m);
	while (s->status && pthread_cond_timedwait(&d->cv, &d->m, &dl) != ETIMEDOUT)
		;
	bool late = s->status != 0;
	if (late && timeout_ns == VA_TIMEOUT_INFINITE) {
		// a frame that does not come (dropped by the decoder): the surface as it is, not a hang
		for (int t = 0; t < 256; t++)
			if (d->pending[t] == s)
				d->pending[t] = NULL;
		s->status = 0;
		d->errors++;
		late = false;
	}
	pthread_mutex_unlock(&d->m);
	return late ? VA_STATUS_ERROR_TIMEDOUT : VA_STATUS_SUCCESS;
}

static VAStatus SyncSurface(VADriverContextP ctx, VASurfaceID id) { return SyncSurface2(ctx, id, VA_TIMEOUT_INFINITE); }

static VAStatus QuerySurfaceStatus(VADriverContextP ctx, VASurfaceID id, VASurfaceStatus *st)
{
	struct surface *s = obj_get(DRV(ctx), id, O_SURFACE);
	if (!s)
		return VA_STATUS_ERROR_INVALID_SURFACE;
	*st = s->status ? VASurfaceRendering : VASurfaceReady;
	return VA_STATUS_SUCCESS;
}

static VAStatus QueryImageFormats(VADriverContextP ctx, VAImageFormat *list, int *n)
{
	list[0] = (VAImageFormat){.fourcc = FOURCC_NV12, .byte_order = VA_LSB_FIRST, .bits_per_pixel = 12};
	*n = 1;
	return VA_STATUS_SUCCESS;
}

static VAStatus image_new(VADriverContextP ctx, struct surface *s, uint32_t w, uint32_t h, VASurfaceID from, VAImage *out)
{
	struct image *im = calloc(1, sizeof(*im));
	struct buffer *b = calloc(1, sizeof(*b));
	if (!im || !b) {
		free(im);
		free(b);
		return VA_STATUS_ERROR_ALLOCATION_FAILED;
	}
	VAImage *i = &im->img;
	i->format = (VAImageFormat){.fourcc = FOURCC_NV12, .byte_order = VA_LSB_FIRST, .bits_per_pixel = 12};
	i->width = (uint16_t)w;
	i->height = (uint16_t)h;
	i->num_planes = 2;
	b->type = VAImageBufferType;
	b->count = 1;
	if (s) {
		i->pitches[0] = s->pitch[0];
		i->pitches[1] = s->pitch[1];
		i->offsets[0] = s->offset[0];
		i->offsets[1] = s->offset[1];
		i->data_size = (uint32_t)s->size;
		b->size = (uint32_t)s->size;
		b->derived = s;
	} else {
		i->pitches[0] = i->pitches[1] = AL(w, 64);
		i->offsets[0] = 0;
		i->offsets[1] = i->pitches[0] * h;
		i->data_size = i->offsets[1] + i->pitches[1] * ((h + 1) / 2);
		b->size = i->data_size;
		b->data = calloc(1, i->data_size);
		if (!b->data) {
			free(im);
			free(b);
			return VA_STATUS_ERROR_ALLOCATION_FAILED;
		}
	}
	i->buf = obj_add(DRV(ctx), b, O_BUFFER);
	im->derived_from = from;
	i->image_id = i->buf == VA_INVALID_ID ? VA_INVALID_ID : obj_add(DRV(ctx), im, O_IMAGE);
	if (i->image_id == VA_INVALID_ID) {
		if (i->buf != VA_INVALID_ID)
			obj_del(DRV(ctx), i->buf);
		free(b->data);
		free(b);
		free(im);
		return VA_STATUS_ERROR_ALLOCATION_FAILED;
	}
	*out = *i;
	return VA_STATUS_SUCCESS;
}

static VAStatus CreateImage(VADriverContextP ctx, VAImageFormat *f, int w, int h, VAImage *out)
{
	if (f->fourcc != FOURCC_NV12)
		return VA_STATUS_ERROR_INVALID_IMAGE_FORMAT;
	return image_new(ctx, NULL, (uint32_t)w, (uint32_t)h, VA_INVALID_ID, out);
}

static VAStatus DeriveImage(VADriverContextP ctx, VASurfaceID sid, VAImage *out)
{
	struct surface *s = obj_get(DRV(ctx), sid, O_SURFACE);
	if (!s)
		return VA_STATUS_ERROR_INVALID_SURFACE;
	SyncSurface(ctx, sid);
	return image_new(ctx, s, s->w, s->h, sid, out);
}

static VAStatus DestroyImage(VADriverContextP ctx, VAImageID id)
{
	struct image *im = obj_get(DRV(ctx), id, O_IMAGE);
	if (!im)
		return VA_STATUS_ERROR_INVALID_IMAGE;
	DestroyBuffer(ctx, im->img.buf);
	obj_del(DRV(ctx), id);
	free(im);
	return VA_STATUS_SUCCESS;
}

static void copy_planes(uint8_t *dst, const uint32_t dp[2], const uint32_t doff[2], const uint8_t *src,
                        const uint32_t sp[2], const uint32_t soff[2], uint32_t w, uint32_t h)
{
	for (uint32_t y = 0; y < h; y++)
		memcpy(dst + doff[0] + (size_t)y * dp[0], src + soff[0] + (size_t)y * sp[0], w);
	for (uint32_t y = 0; y < (h + 1) / 2; y++)
		memcpy(dst + doff[1] + (size_t)y * dp[1], src + soff[1] + (size_t)y * sp[1], w);
}

static VAStatus GetImage(VADriverContextP ctx, VASurfaceID sid, int x, int y, unsigned int w, unsigned int h, VAImageID iid)
{
	struct surface *s = obj_get(DRV(ctx), sid, O_SURFACE);
	struct image *im = obj_get(DRV(ctx), iid, O_IMAGE);
	struct buffer *b = im ? obj_get(DRV(ctx), im->img.buf, O_BUFFER) : NULL;
	if (!s || !b || x || y || w > im->img.width || h > im->img.height || w > s->w || h > s->h)
		return VA_STATUS_ERROR_INVALID_PARAMETER;
	SyncSurface(ctx, sid);
	if (b->derived)
		return VA_STATUS_SUCCESS;
	copy_planes(b->data, im->img.pitches, im->img.offsets, s->map, s->pitch, s->offset, w, h);
	return VA_STATUS_SUCCESS;
}

static VAStatus PutImage(VADriverContextP ctx, VASurfaceID sid, VAImageID iid, int sx, int sy, unsigned int sw,
                         unsigned int sh, int dx, int dy, unsigned int dw, unsigned int dh)
{
	struct surface *s = obj_get(DRV(ctx), sid, O_SURFACE);
	struct image *im = obj_get(DRV(ctx), iid, O_IMAGE);
	struct buffer *b = im ? obj_get(DRV(ctx), im->img.buf, O_BUFFER) : NULL;
	if (!s || !b || sx || sy || dx || dy || sw != dw || sh != dh || dw > s->w || dh > s->h ||
	    dw > im->img.width || dh > im->img.height)
		return VA_STATUS_ERROR_INVALID_PARAMETER;
	if (b->derived)
		return VA_STATUS_SUCCESS;
	copy_planes(s->map, s->pitch, s->offset, b->data, im->img.pitches, im->img.offsets, dw, dh);
	return VA_STATUS_SUCCESS;
}

static VAStatus ExportSurfaceHandle(VADriverContextP ctx, VASurfaceID sid, uint32_t mem_type, uint32_t flags, void *out)
{
	struct surface *s = obj_get(DRV(ctx), sid, O_SURFACE);
	if (!s)
		return VA_STATUS_ERROR_INVALID_SURFACE;
	if (mem_type != VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2)
		return VA_STATUS_ERROR_UNSUPPORTED_MEMORY_TYPE;
	VADRMPRIMESurfaceDescriptor *d = out;
	memset(d, 0, sizeof(*d));
	d->fourcc = FOURCC_NV12;
	d->width = s->w;
	d->height = s->h;
	d->num_objects = 1;
	d->objects[0].fd = fcntl(s->fd, F_DUPFD_CLOEXEC, 0);
	d->objects[0].size = (uint32_t)s->size;
	d->objects[0].drm_format_modifier = 0; // linear
	if (flags & VA_EXPORT_SURFACE_SEPARATE_LAYERS) {
		d->num_layers = 2;
		d->layers[0] = (typeof(d->layers[0])){.drm_format = DRM_R8, .num_planes = 1, .object_index = {0},
		                                      .offset = {s->offset[0]}, .pitch = {s->pitch[0]}};
		d->layers[1] = (typeof(d->layers[1])){.drm_format = DRM_GR88, .num_planes = 1, .object_index = {0},
		                                      .offset = {s->offset[1]}, .pitch = {s->pitch[1]}};
	} else {
		d->num_layers = 1;
		d->layers[0] = (typeof(d->layers[0])){.drm_format = DRM_NV12, .num_planes = 2, .object_index = {0, 0},
		                                      .offset = {s->offset[0], s->offset[1]}, .pitch = {s->pitch[0], s->pitch[1]}};
	}
	return d->objects[0].fd < 0 ? VA_STATUS_ERROR_ALLOCATION_FAILED : VA_STATUS_SUCCESS;
}

static VAStatus Terminate(VADriverContextP ctx)
{
	struct drv *d = DRV(ctx);
	for (uint32_t i = 1; i < MAXOBJ; i++) {
		struct obj *o = d->obj[i];
		if (o && o->type == O_CONTEXT)
			DestroyContext(ctx, i);
	}
	for (uint32_t i = 1; i < MAXOBJ; i++) {
		struct obj *o = d->obj[i];
		if (!o)
			continue;
		if (o->type == O_SURFACE)
			surface_free((struct surface *)o);
		else if (o->type == O_BUFFER) {
			free(((struct buffer *)o)->data);
			free(o);
		} else
			free(o);
		d->obj[i] = NULL;
	}
	free(d);
	ctx->pDriverData = NULL;
	return VA_STATUS_SUCCESS;
}

static VAStatus unimplemented(void) { return VA_STATUS_ERROR_UNIMPLEMENTED; }

// libva looks for __vaDriverInit_<major>_<minor> from its own version down: 1.22 (libva 2.22, Holo's and the
// Flatpak runtime's) and the libva releases after it
EXPORT VAStatus __vaDriverInit_1_22(VADriverContextP ctx)
{
	struct drv *d = calloc(1, sizeof(*d));
	if (!d)
		return VA_STATUS_ERROR_ALLOCATION_FAILED;
	pthread_mutex_init(&d->lock, NULL);
	ctx->pDriverData = d;
	ctx->version_major = VA_MAJOR_VERSION;
	ctx->version_minor = VA_MINOR_VERSION;
	ctx->max_profiles = sizeof(profiles) / sizeof(profiles[0]);
	ctx->max_entrypoints = 1;
	ctx->max_attributes = 1;
	ctx->max_image_formats = 1;
	ctx->max_subpic_formats = 1;
	ctx->max_display_attributes = 1;
	ctx->str_vendor = "Quest 1 venus VA-API driver";
	struct VADriverVTable *v = ctx->vtable;
	// what libva wants filled in (va.c, va_checkVtable) and is of no use here; the optional ones stay NULL, so that
	// libva falls back from them (vaMapBuffer2 to vaMapBuffer...)
#define STUB(f) v->f = (__typeof__(v->f))(void (*)(void))unimplemented
	STUB(vaPutSurface);
	STUB(vaSetImagePalette);
	STUB(vaQuerySubpictureFormats);
	STUB(vaCreateSubpicture);
	STUB(vaDestroySubpicture);
	STUB(vaSetSubpictureImage);
	STUB(vaSetSubpictureChromakey);
	STUB(vaSetSubpictureGlobalAlpha);
	STUB(vaAssociateSubpicture);
	STUB(vaDeassociateSubpicture);
	STUB(vaQueryDisplayAttributes);
	STUB(vaGetDisplayAttributes);
	STUB(vaSetDisplayAttributes);
#undef STUB
	v->vaTerminate = Terminate;
	v->vaQueryConfigProfiles = QueryConfigProfiles;
	v->vaQueryConfigEntrypoints = QueryConfigEntrypoints;
	v->vaGetConfigAttributes = GetConfigAttributes;
	v->vaCreateConfig = CreateConfig;
	v->vaDestroyConfig = DestroyConfig;
	v->vaQueryConfigAttributes = QueryConfigAttributes;
	v->vaCreateSurfaces = CreateSurfaces;
	v->vaCreateSurfaces2 = CreateSurfaces2;
	v->vaDestroySurfaces = DestroySurfaces;
	v->vaCreateContext = CreateContext;
	v->vaDestroyContext = DestroyContext;
	v->vaCreateBuffer = CreateBuffer;
	v->vaBufferSetNumElements = BufferSetNumElements;
	v->vaMapBuffer = MapBuffer;
	v->vaUnmapBuffer = UnmapBuffer;
	v->vaDestroyBuffer = DestroyBuffer;
	v->vaBufferInfo = BufferInfo;
	v->vaBeginPicture = BeginPicture;
	v->vaRenderPicture = RenderPicture;
	v->vaEndPicture = EndPicture;
	v->vaSyncSurface = SyncSurface;
	v->vaSyncSurface2 = SyncSurface2;
	v->vaQuerySurfaceStatus = QuerySurfaceStatus;
	v->vaQuerySurfaceAttributes = QuerySurfaceAttributes;
	v->vaQueryImageFormats = QueryImageFormats;
	v->vaCreateImage = CreateImage;
	v->vaDeriveImage = DeriveImage;
	v->vaDestroyImage = DestroyImage;
	v->vaGetImage = GetImage;
	v->vaPutImage = PutImage;
	v->vaExportSurfaceHandle = ExportSurfaceHandle;
	return VA_STATUS_SUCCESS;
}
