// libquest1_gbm.so: a GBM device and a DRM render node for X11 programs, on the Quest 1 where there is neither.
//
// Chromium on X11 makes its native pixmaps (the dma-bufs that hardware-decoded video frames and GPU memory buffers
// are) through GBM, on the render node the X server hands out with DRI3 Open (ui/gfx/linux/gbm_support_x11.cc), and
// imports them in its GPU process the same way. The headset has no DRM driver (/dev/dri is empty) and Steam's X
// server is Xvfb, which has no DRI3: no native pixmap at all, so no hardware video decoding (VaapiVideoDecoder hands
// out its frames as native pixmaps) and every software-decoded frame copied into a texture by the GPU process.
// Preloaded into such a program, this library gives it:
//  - DRI3, answered here on the client side of the X connection (Chromium writes its X requests itself and sends
//    them with xcb_send_request): QueryExtension("DRI3") says present with an opcode of ours, and the requests
//    sent with that opcode go to the server as GetInputFocus (or NoOperation for those without a reply), which keeps
//    the sequence numbers; their replies are rewritten. DRI3 Open gives the render node below; GetSupportedModifiers
//    gives none (linear); the others are refused by doing nothing (nothing here draws on X pixmaps).
//  - The render node: /dev/null, which libdrm's functions asked about it here call a render node named "quest1"
//    (drmGetVersion, drmGetNodeTypeFromFd, the device name): libva then loads quest1_drv_video.so for it
//    (src/vaapi/quest1_drv_video.c), and Chromium takes it with --render-node-override=/dev/null.
//  - GBM on that node: buffers are ION buffers (the system heap, uncached: written by the CPU or by venus, read by
//    the GPU), linear, with the row pitch the Adreno's Vulkan driver gives a linear image (64-byte rows) so that the
//    Vulkan layer imports them (src/vklayer-steamvr/quest1_modifier.c), and NV12 in venus's layout (rows of 128
//    bytes, planes of 32 and 16 rows), which is what the decoder writes and what the layer imports as a frame.
// DRI3 is answered in Chromium's GPU process (--type=gpu-process) or with QUEST1_GBM=1 only; the render node and
// GBM answer for /dev/null wherever they are asked. Everything else is passed on.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/uio.h>
#include <unistd.h>

#define EXPORT __attribute__((visibility("default")))
#define AL(x, a) (((x) + (a)-1) / (a) * (a))
#define LOG(...) fprintf(stderr, "quest1_gbm: " __VA_ARGS__)

static int active = -1;
static pid_t active_pid;

static bool on(void)
{
	// decided again in a child: Chromium starts its processes with a fork (zypak in the Flatpak) and renames them
	if (active_pid != getpid()) {
		active = -1;
		active_pid = getpid();
	}
	if (active < 0) {
		const char *e = getenv("QUEST1_GBM");
		active = e && *e ? atoi(e) > 0 : 0;
		if (!active) {
			char buf[4096];
			int fd = open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
			ssize_t n = fd >= 0 ? read(fd, buf, sizeof(buf) - 1) : -1;
			if (fd >= 0)
				close(fd);
			// Chromium rewrites its command line as one string (its process title): search it as text
			for (ssize_t i = 0; i < n; i++)
				if (!buf[i])
					buf[i] = ' ';
			if (n > 0) {
				buf[n] = 0;
				active = strstr(buf, "--type=gpu-process ") != NULL;
			}
		}
	}
	return active > 0;
}

__attribute__((constructor)) static void init(void) { on(); } // before the program renames itself

// --- the render node ---------------------------------------------------------------------------------------------

#define NODE_PATH "/dev/null"
#define NODE_NAME "quest1"

static bool is_node(int fd)
{
	struct stat st;
	// in any process: nothing else asks libdrm or GBM about /dev/null (Chromium opens the node before it names its
	// GPU process, so on() could not tell yet)
	return fd >= 0 && fstat(fd, &st) == 0 && S_ISCHR(st.st_mode) && st.st_rdev == makedev(1, 3);
}

#define NEXT(ret, name, args)                                                                                          \
	static ret(*real) args;                                                                                        \
	if (!real)                                                                                                     \
		*(void **)&real = dlsym(RTLD_NEXT, name);

typedef struct {
	int version_major, version_minor, version_patchlevel;
	int name_len;
	char *name;
	int date_len;
	char *date;
	int desc_len;
	char *desc;
} drm_version;

EXPORT drm_version *drmGetVersion(int fd)
{
	NEXT(drm_version *, "drmGetVersion", (int));
	if (!is_node(fd))
		return real ? real(fd) : NULL;
	drm_version *v = calloc(1, sizeof(*v));
	if (!v)
		return NULL;
	v->version_major = 1;
	v->name = strdup(NODE_NAME);
	v->name_len = (int)strlen(NODE_NAME);
	v->date = strdup("20261205");
	v->date_len = 8;
	v->desc = strdup("Quest 1 venus video decoder");
	v->desc_len = (int)strlen(v->desc);
	return v;
}

EXPORT void drmFreeVersion(drm_version *v)
{
	NEXT(void, "drmFreeVersion", (drm_version *));
	if (v && v->name && !strcmp(v->name, NODE_NAME) && v->desc && !strncmp(v->desc, "Quest 1", 7)) {
		free(v->name);
		free(v->date);
		free(v->desc);
		free(v);
		return;
	}
	if (real)
		real(v);
}

// Chromium has its own libdrm, linked in: its drmGetVersion() asks the kernel, DRM_IOCTL_VERSION, which is answered
// here for the node (twice, as libdrm asks: the lengths, then the strings).
struct drm_version_ioc {
	int version_major, version_minor, version_patchlevel;
	size_t name_len;
	char *name;
	size_t date_len;
	char *date;
	size_t desc_len;
	char *desc;
};
#define DRM_IOCTL_VERSION _IOWR('d', 0x00, struct drm_version_ioc)

static void put_str(char *dst, size_t *len, const char *s)
{
	size_t n = strlen(s);
	if (dst && *len)
		memcpy(dst, s, *len < n ? *len : n);
	*len = n;
}

EXPORT int ioctl(int fd, unsigned long req, ...)
{
	static int (*real)(int, unsigned long, void *);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "ioctl");
	va_list ap;
	va_start(ap, req);
	void *arg = va_arg(ap, void *);
	va_end(ap);
	if (req == DRM_IOCTL_VERSION && is_node(fd)) {
		struct drm_version_ioc *v = arg;
		v->version_major = 1;
		v->version_minor = v->version_patchlevel = 0;
		put_str(v->name, &v->name_len, NODE_NAME);
		put_str(v->date, &v->date_len, "20261205");
		put_str(v->desc, &v->desc_len, "Quest 1 venus video decoder");
		return 0;
	}
	return real(fd, req, arg);
}

#define DRM_NODE_RENDER 2

EXPORT int drmGetNodeTypeFromFd(int fd)
{
	NEXT(int, "drmGetNodeTypeFromFd", (int));
	if (is_node(fd))
		return DRM_NODE_RENDER;
	return real ? real(fd) : -1;
}

EXPORT char *drmGetDeviceNameFromFd2(int fd)
{
	NEXT(char *, "drmGetDeviceNameFromFd2", (int));
	if (is_node(fd))
		return strdup(NODE_PATH);
	return real ? real(fd) : NULL;
}

EXPORT char *drmGetRenderDeviceNameFromFd(int fd)
{
	NEXT(char *, "drmGetRenderDeviceNameFromFd", (int));
	if (is_node(fd))
		return strdup(NODE_PATH);
	return real ? real(fd) : NULL;
}

// --- DRI3, on the client side --------------------------------------------------------------------------------------

typedef struct xcb_connection_t xcb_connection_t;
typedef struct {
	size_t count;
	void *ext;
	uint8_t opcode;
	uint8_t isvoid;
} xcb_protocol_request_t;
typedef struct {
	uint8_t response_type, error_code;
	uint16_t sequence;
	uint32_t resource_id;
	uint16_t minor_code;
	uint8_t major_code, pad0;
	uint32_t pad[5], full_sequence;
} xcb_generic_error_t;
enum { XCB_REQUEST_CHECKED = 1, XCB_REQUEST_RAW = 2, XCB_REQUEST_DISCARD_REPLY = 4, XCB_REQUEST_REPLY_FDS = 8 };

#define X_QUERY_EXTENSION 98
#define X_GET_INPUT_FOCUS 43
#define X_NO_OPERATION 127
#define DRI3_OPCODE 254 // ours: far above the ~30 extensions Xvfb numbers from 128
enum { DRI3_QUERY_VERSION = 0, DRI3_OPEN = 1, DRI3_GET_SUPPORTED_MODIFIERS = 6 };
enum { FIX_QUERY_EXTENSION = 1, FIX_VERSION, FIX_OPEN, FIX_MODIFIERS };

static struct {
	xcb_connection_t *c;
	uint64_t seq;
	int kind;
} fixes[32];
static pthread_mutex_t fix_lock = PTHREAD_MUTEX_INITIALIZER;

static void fix_add(xcb_connection_t *c, uint64_t seq, int kind)
{
	pthread_mutex_lock(&fix_lock);
	for (unsigned i = 0; i < 32; i++)
		if (!fixes[i].kind) {
			fixes[i].c = c;
			fixes[i].seq = seq;
			fixes[i].kind = kind;
			break;
		}
	pthread_mutex_unlock(&fix_lock);
}

static int fix_take(xcb_connection_t *c, uint64_t seq)
{
	int kind = 0;
	pthread_mutex_lock(&fix_lock);
	for (unsigned i = 0; i < 32 && !kind; i++)
		if (fixes[i].kind && fixes[i].c == c && (uint32_t)fixes[i].seq == (uint32_t)seq) {
			kind = fixes[i].kind;
			fixes[i].kind = 0;
		}
	pthread_mutex_unlock(&fix_lock);
	return kind;
}

//! The first bytes of a request, gathered from its buffers.
static size_t gather(const struct iovec *v, size_t count, uint8_t *out, size_t max)
{
	size_t n = 0;
	for (size_t i = 0; i < count && n < max; i++) {
		size_t k = v[i].iov_len < max - n ? v[i].iov_len : max - n;
		memcpy(out + n, v[i].iov_base, k);
		n += k;
	}
	return n;
}

typedef uint64_t (*send64_fn)(xcb_connection_t *, int, struct iovec *, const xcb_protocol_request_t *);

//! Our sequence for a request of the fake DRI3 (sent as GetInputFocus or NoOperation), or 0 when it is not one.
static uint64_t dri3_send(xcb_connection_t *c, int flags, struct iovec *vector, const xcb_protocol_request_t *req,
                          send64_fn send, uint64_t *seq)
{
	if (!on() || !(flags & XCB_REQUEST_RAW) || !req || req->ext)
		return 0;
	uint8_t h[64];
	size_t n = gather(vector, req->count, h, sizeof(h));
	if (n < 4)
		return 0;
	if (h[0] == X_QUERY_EXTENSION && n >= 12) {
		uint16_t len = (uint16_t)(h[4] | h[5] << 8);
		if (len == 4 && n >= 12 && !memcmp(h + 8, "DRI3", 4)) {
			*seq = send(c, flags, vector, req);
			fix_add(c, *seq, FIX_QUERY_EXTENSION);
			return 1;
		}
		return 0;
	}
	if (h[0] != DRI3_OPCODE)
		return 0;
	int kind = h[1] == DRI3_QUERY_VERSION ? FIX_VERSION
	           : h[1] == DRI3_OPEN       ? FIX_OPEN
	           : h[1] == DRI3_GET_SUPPORTED_MODIFIERS ? FIX_MODIFIERS
	                                                  : 0;
	// two spare slots before the vector, as xcb wants them
	static __thread uint8_t body[4];
	struct iovec v[3];
	body[0] = kind ? X_GET_INPUT_FOCUS : X_NO_OPERATION;
	body[1] = 0;
	body[2] = 1;
	body[3] = 0;
	v[2].iov_base = body;
	v[2].iov_len = 4;
	xcb_protocol_request_t r = {1, NULL, body[0], (uint8_t)!kind};
	*seq = send(c, (flags & ~XCB_REQUEST_REPLY_FDS) | XCB_REQUEST_RAW, &v[2], &r);
	if (kind)
		fix_add(c, *seq, kind);
	else
		LOG("DRI3 request %u ignored\n", h[1]);
	return 1;
}

static uint64_t send64_real(xcb_connection_t *c, int flags, struct iovec *v, const xcb_protocol_request_t *r)
{
	NEXT(uint64_t, "xcb_send_request64", (xcb_connection_t *, int, struct iovec *, const xcb_protocol_request_t *));
	return real(c, flags, v, r);
}

static uint64_t send32_real(xcb_connection_t *c, int flags, struct iovec *v, const xcb_protocol_request_t *r)
{
	NEXT(unsigned int, "xcb_send_request", (xcb_connection_t *, int, struct iovec *, const xcb_protocol_request_t *));
	return real(c, flags, v, r);
}

EXPORT uint64_t xcb_send_request64(xcb_connection_t *c, int flags, struct iovec *vector, const xcb_protocol_request_t *req)
{
	uint64_t seq;
	if (dri3_send(c, flags, vector, req, send64_real, &seq))
		return seq;
	return send64_real(c, flags, vector, req);
}

EXPORT unsigned int xcb_send_request(xcb_connection_t *c, int flags, struct iovec *vector, const xcb_protocol_request_t *req)
{
	uint64_t seq;
	if (dri3_send(c, flags, vector, req, send32_real, &seq))
		return (unsigned int)seq;
	return (unsigned int)send32_real(c, flags, vector, req);
}

static int node_fd(void)
{
	return open(NODE_PATH, O_RDWR | O_CLOEXEC);
}

//! The reply to a request of ours, made from the server's: freed and replaced when it must grow (Open's fd).
static void *fix_reply(int kind, uint8_t *r)
{
	if (!r)
		return r;
	switch (kind) {
	case FIX_QUERY_EXTENSION:
		r[8] = 1; // present
		r[9] = DRI3_OPCODE;
		r[10] = r[11] = 0; // first event, first error
		return r;
	case FIX_VERSION: { // version 1.2
		uint32_t v[2] = {1, 2};
		r[1] = 0;
		memset(r + 4, 0, 28);
		memcpy(r + 8, v, 8);
		return r;
	}
	case FIX_MODIFIERS: // no window nor screen modifiers: linear
		r[1] = 0;
		memset(r + 4, 0, 28);
		return r;
	case FIX_OPEN: {
		uint8_t *o = malloc(32 + sizeof(int));
		if (!o)
			return r;
		memcpy(o, r, 32);
		free(r);
		o[1] = 1; // nfd
		memset(o + 4, 0, 28);
		int fd = node_fd();
		memcpy(o + 32, &fd, sizeof(fd)); // where xcb_get_reply_fds finds a reply's fds
		return o;
	}
	}
	return r;
}

EXPORT void *xcb_wait_for_reply64(xcb_connection_t *c, uint64_t seq, xcb_generic_error_t **e)
{
	NEXT(void *, "xcb_wait_for_reply64", (xcb_connection_t *, uint64_t, xcb_generic_error_t **));
	void *r = real(c, seq, e);
	int kind = r && on() ? fix_take(c, seq) : 0;
	return kind ? fix_reply(kind, r) : r;
}

EXPORT void *xcb_wait_for_reply(xcb_connection_t *c, unsigned int seq, xcb_generic_error_t **e)
{
	NEXT(void *, "xcb_wait_for_reply", (xcb_connection_t *, unsigned int, xcb_generic_error_t **));
	void *r = real(c, seq, e);
	int kind = r && on() ? fix_take(c, seq) : 0;
	return kind ? fix_reply(kind, r) : r;
}

EXPORT int xcb_poll_for_reply64(xcb_connection_t *c, uint64_t seq, void **reply, xcb_generic_error_t **e)
{
	NEXT(int, "xcb_poll_for_reply64", (xcb_connection_t *, uint64_t, void **, xcb_generic_error_t **));
	int got = real(c, seq, reply, e);
	int kind = got && reply && *reply && on() ? fix_take(c, seq) : 0;
	if (kind)
		*reply = fix_reply(kind, *reply);
	return got;
}

EXPORT int xcb_poll_for_reply(xcb_connection_t *c, unsigned int seq, void **reply, xcb_generic_error_t **e)
{
	NEXT(int, "xcb_poll_for_reply", (xcb_connection_t *, unsigned int, void **, xcb_generic_error_t **));
	int got = real(c, seq, reply, e);
	int kind = got && reply && *reply && on() ? fix_take(c, seq) : 0;
	if (kind)
		*reply = fix_reply(kind, *reply);
	return got;
}

// --- GBM -----------------------------------------------------------------------------------------------------------

#define FOURCC(a, b, c, d) ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)
#define F_R8 FOURCC('R', '8', ' ', ' ')
#define F_GR88 FOURCC('G', 'R', '8', '8')
#define F_RG88 FOURCC('R', 'G', '8', '8')
#define F_ARGB8888 FOURCC('A', 'R', '2', '4')
#define F_XRGB8888 FOURCC('X', 'R', '2', '4')
#define F_ABGR8888 FOURCC('A', 'B', '2', '4')
#define F_XBGR8888 FOURCC('X', 'B', '2', '4')
#define F_RGB565 FOURCC('R', 'G', '1', '6')
#define F_NV12 FOURCC('N', 'V', '1', '2')
#define MOD_LINEAR 0ull
#define MOD_INVALID 0x00ffffffffffffffull

struct gbm_device {
	int fd;
	uint32_t magic;
};
#define DEV_MAGIC 0x71676d62u // "qgmb"

union gbm_bo_handle {
	void *ptr;
	int32_t s32;
	uint32_t u32;
	int64_t s64;
	uint64_t u64;
};

struct gbm_bo {
	struct gbm_device *dev;
	uint32_t width, height, format, planes;
	uint32_t stride[2], offset[2];
	size_t size;
	int fd;
	void *map;
	union gbm_bo_handle handle;
	void *user;
	void (*destroy_user)(struct gbm_bo *, void *); // the program's, called as the buffer goes
};

struct gbm_import_fd_modifier_data {
	uint32_t width, height, format, num_fds;
	int fds[4];
	int strides[4];
	int offsets[4];
	uint64_t modifier;
};
#define GBM_BO_IMPORT_FD 0x5503
#define GBM_BO_IMPORT_FD_MODIFIER 0x5504

static uint32_t bpp(uint32_t f)
{
	switch (f) {
	case F_R8: return 1;
	case F_GR88:
	case F_RG88:
	case F_RGB565: return 2;
	case F_ARGB8888:
	case F_XRGB8888:
	case F_ABGR8888:
	case F_XBGR8888: return 4;
	case F_NV12: return 1;
	default: return 0;
	}
}

//! The layout of a w x h buffer of format f, as the Adreno's linear images and venus's frames have it.
static size_t layout(uint32_t f, uint32_t w, uint32_t h, uint32_t *planes, uint32_t stride[2], uint32_t offset[2])
{
	if (f == F_NV12) {
		uint32_t s = AL(w, 128), y = s * AL(h, 32), uv = s * AL((h + 1) / 2, 16);
		uint32_t extra = 8 * s > 16384 ? 8 * s : 16384; // VENUS_BUFFER_SIZE (quest1_modifier_export.c)
		*planes = 2;
		stride[0] = stride[1] = s;
		offset[0] = 0;
		offset[1] = y;
		return AL((size_t)y + uv + 4096 + extra, 4096);
	}
	*planes = 1;
	stride[0] = AL(w * bpp(f), 64);
	offset[0] = 0;
	stride[1] = offset[1] = 0;
	return AL((size_t)stride[0] * h, 4096);
}

// legacy ION (kernel 4.4)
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
	struct ion_fd_data fd = {.handle = a.handle};
	int r = ioctl(ion, ION_IOC_SHARE, &fd);
	ioctl(ion, ION_IOC_FREE, &a.handle); // the fd keeps the buffer
	return r < 0 ? -1 : fd.fd;
}

static uint32_t next_handle = 1;

EXPORT struct gbm_device *gbm_create_device(int fd)
{
	NEXT(struct gbm_device *, "gbm_create_device", (int));
	if (!is_node(fd))
		return real ? real(fd) : NULL;
	struct gbm_device *d = calloc(1, sizeof(*d));
	if (d) {
		d->fd = fd;
		d->magic = DEV_MAGIC;
		LOG("GBM device on the render node (ION buffers)\n");
	}
	return d;
}

static bool ours(struct gbm_device *d) { return d && d->magic == DEV_MAGIC; }
static bool ours_bo(struct gbm_bo *b) { return b && ours(b->dev); }

EXPORT void gbm_device_destroy(struct gbm_device *d)
{
	NEXT(void, "gbm_device_destroy", (struct gbm_device *));
	if (!ours(d)) {
		if (real)
			real(d);
		return;
	}
	d->magic = 0;
	free(d);
}

EXPORT int gbm_device_get_fd(struct gbm_device *d)
{
	NEXT(int, "gbm_device_get_fd", (struct gbm_device *));
	return ours(d) ? d->fd : real ? real(d) : -1;
}

EXPORT int gbm_device_is_format_supported(struct gbm_device *d, uint32_t format, uint32_t flags)
{
	NEXT(int, "gbm_device_is_format_supported", (struct gbm_device *, uint32_t, uint32_t));
	if (!ours(d))
		return real ? real(d, format, flags) : 0;
	return bpp(format) != 0;
}

EXPORT int gbm_device_get_format_modifier_plane_count(struct gbm_device *d, uint32_t format, uint64_t modifier)
{
	NEXT(int, "gbm_device_get_format_modifier_plane_count", (struct gbm_device *, uint32_t, uint64_t));
	if (!ours(d))
		return real ? real(d, format, modifier) : -1;
	return !bpp(format) || modifier != MOD_LINEAR ? -1 : format == F_NV12 ? 2 : 1;
}

static struct gbm_bo *bo_new(struct gbm_device *d, uint32_t w, uint32_t h, uint32_t format)
{
	if (!bpp(format) || !w || !h || w > 8192 || h > 8192)
		return NULL;
	struct gbm_bo *b = calloc(1, sizeof(*b));
	if (!b)
		return NULL;
	b->dev = d;
	b->width = w;
	b->height = h;
	b->format = format;
	b->size = layout(format, w, h, &b->planes, b->stride, b->offset);
	b->fd = -1;
	b->handle.u32 = __atomic_fetch_add(&next_handle, 1, __ATOMIC_RELAXED);
	return b;
}

EXPORT struct gbm_bo *gbm_bo_create(struct gbm_device *d, uint32_t w, uint32_t h, uint32_t format, uint32_t flags)
{
	NEXT(struct gbm_bo *, "gbm_bo_create", (struct gbm_device *, uint32_t, uint32_t, uint32_t, uint32_t));
	if (!ours(d))
		return real ? real(d, w, h, format, flags) : NULL;
	struct gbm_bo *b = bo_new(d, w, h, format);
	if (b && (b->fd = ion_alloc(b->size)) < 0) {
		free(b);
		b = NULL;
	}
	if (!b)
		errno = EINVAL;
	return b;
}

EXPORT struct gbm_bo *gbm_bo_create_with_modifiers(struct gbm_device *d, uint32_t w, uint32_t h, uint32_t format,
                                                   const uint64_t *mods, unsigned int count)
{
	NEXT(struct gbm_bo *, "gbm_bo_create_with_modifiers",
	     (struct gbm_device *, uint32_t, uint32_t, uint32_t, const uint64_t *, unsigned int));
	if (!ours(d))
		return real ? real(d, w, h, format, mods, count) : NULL;
	bool linear = !count;
	for (unsigned i = 0; i < count; i++)
		linear |= mods[i] == MOD_LINEAR || mods[i] == MOD_INVALID;
	if (!linear) {
		errno = ENOSYS;
		return NULL;
	}
	return gbm_bo_create(d, w, h, format, 0);
}

EXPORT struct gbm_bo *gbm_bo_create_with_modifiers2(struct gbm_device *d, uint32_t w, uint32_t h, uint32_t format,
                                                    const uint64_t *mods, unsigned int count, uint32_t flags)
{
	NEXT(struct gbm_bo *, "gbm_bo_create_with_modifiers2",
	     (struct gbm_device *, uint32_t, uint32_t, uint32_t, const uint64_t *, unsigned int, uint32_t));
	if (!ours(d))
		return real ? real(d, w, h, format, mods, count, flags) : NULL;
	return gbm_bo_create_with_modifiers(d, w, h, format, mods, count);
}

EXPORT struct gbm_bo *gbm_bo_import(struct gbm_device *d, uint32_t type, void *buffer, uint32_t flags)
{
	NEXT(struct gbm_bo *, "gbm_bo_import", (struct gbm_device *, uint32_t, void *, uint32_t));
	if (!ours(d))
		return real ? real(d, type, buffer, flags) : NULL;
	if (type != GBM_BO_IMPORT_FD_MODIFIER) {
		errno = EINVAL;
		return NULL;
	}
	const struct gbm_import_fd_modifier_data *in = buffer;
	struct gbm_bo *b = bo_new(d, in->width, in->height, in->format);
	if (!b || (in->modifier != MOD_LINEAR && in->modifier != MOD_INVALID) || in->num_fds < 1) {
		free(b);
		errno = EINVAL;
		return NULL;
	}
	// one buffer for all planes (as everything here makes them)
	for (uint32_t p = 1; p < in->num_fds && p < 4; p++)
		if (in->fds[p] != in->fds[0]) {
			struct stat a, c;
			if (fstat(in->fds[0], &a) || fstat(in->fds[p], &c) || a.st_ino != c.st_ino) {
				free(b);
				errno = EINVAL;
				return NULL;
			}
		}
	for (uint32_t p = 0; p < b->planes; p++) {
		b->stride[p] = (uint32_t)in->strides[p < in->num_fds ? p : 0];
		b->offset[p] = (uint32_t)in->offsets[p < in->num_fds ? p : 0];
	}
	off_t end = lseek(in->fds[0], 0, SEEK_END);
	lseek(in->fds[0], 0, SEEK_SET);
	if (end > 0)
		b->size = (size_t)end;
	b->fd = fcntl(in->fds[0], F_DUPFD_CLOEXEC, 0);
	if (b->fd < 0) {
		free(b);
		return NULL;
	}
	return b;
}

EXPORT void gbm_bo_destroy(struct gbm_bo *b)
{
	NEXT(void, "gbm_bo_destroy", (struct gbm_bo *));
	if (!ours_bo(b)) {
		if (real)
			real(b);
		return;
	}
	if (b->destroy_user)
		b->destroy_user(b, b->user);
	if (b->map)
		munmap(b->map, b->size);
	if (b->fd >= 0)
		close(b->fd);
	b->dev = NULL;
	free(b);
}

#define BO_GET(ret, name, expr, deflt)                                                                                 \
	EXPORT ret name(struct gbm_bo *b)                                                                              \
	{                                                                                                              \
		NEXT(ret, #name, (struct gbm_bo *));                                                                   \
		if (!ours_bo(b))                                                                                       \
			return real ? real(b) : deflt;                                                                 \
		return expr;                                                                                           \
	}
BO_GET(uint32_t, gbm_bo_get_width, b->width, 0)
BO_GET(uint32_t, gbm_bo_get_height, b->height, 0)
BO_GET(uint32_t, gbm_bo_get_format, b->format, 0)
BO_GET(uint32_t, gbm_bo_get_stride, b->stride[0], 0)
BO_GET(uint32_t, gbm_bo_get_bpp, bpp(b->format) * 8, 0)
BO_GET(uint64_t, gbm_bo_get_modifier, MOD_LINEAR, MOD_INVALID)
BO_GET(int, gbm_bo_get_plane_count, (int)b->planes, 0)
BO_GET(struct gbm_device *, gbm_bo_get_device, b->dev, NULL)
BO_GET(int, gbm_bo_get_fd, fcntl(b->fd, F_DUPFD_CLOEXEC, 0), -1)

EXPORT union gbm_bo_handle gbm_bo_get_handle(struct gbm_bo *b)
{
	NEXT(union gbm_bo_handle, "gbm_bo_get_handle", (struct gbm_bo *));
	union gbm_bo_handle none = {0};
	if (!ours_bo(b))
		return real ? real(b) : none;
	return b->handle;
}

#define PLANE_GET(ret, name, expr, deflt)                                                                              \
	EXPORT ret name(struct gbm_bo *b, int plane)                                                                   \
	{                                                                                                              \
		NEXT(ret, #name, (struct gbm_bo *, int));                                                              \
		if (!ours_bo(b))                                                                                       \
			return real ? real(b, plane) : deflt;                                                          \
		if (plane < 0 || (uint32_t)plane >= b->planes)                                                         \
			return deflt;                                                                                  \
		return expr;                                                                                           \
	}
PLANE_GET(uint32_t, gbm_bo_get_stride_for_plane, b->stride[plane], 0)
PLANE_GET(uint32_t, gbm_bo_get_offset, b->offset[plane], 0)
PLANE_GET(int, gbm_bo_get_fd_for_plane, fcntl(b->fd, F_DUPFD_CLOEXEC, 0), -1)

EXPORT union gbm_bo_handle gbm_bo_get_handle_for_plane(struct gbm_bo *b, int plane)
{
	NEXT(union gbm_bo_handle, "gbm_bo_get_handle_for_plane", (struct gbm_bo *, int));
	union gbm_bo_handle none = {0};
	if (!ours_bo(b))
		return real ? real(b, plane) : none;
	return b->handle;
}

EXPORT void gbm_bo_set_user_data(struct gbm_bo *b, void *data, void (*destroy)(struct gbm_bo *, void *))
{
	NEXT(void, "gbm_bo_set_user_data", (struct gbm_bo *, void *, void (*)(struct gbm_bo *, void *)));
	if (!ours_bo(b)) {
		if (real)
			real(b, data, destroy);
		return;
	}
	b->user = data;
	b->destroy_user = destroy;
}

EXPORT void *gbm_bo_get_user_data(struct gbm_bo *b)
{
	NEXT(void *, "gbm_bo_get_user_data", (struct gbm_bo *));
	if (!ours_bo(b))
		return real ? real(b) : NULL;
	return b->user;
}

EXPORT void *gbm_bo_map(struct gbm_bo *b, uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t flags,
                        uint32_t *stride, void **map_data)
{
	NEXT(void *, "gbm_bo_map",
	     (struct gbm_bo *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t *, void **));
	if (!ours_bo(b))
		return real ? real(b, x, y, w, h, flags, stride, map_data) : NULL;
	if (!b->map) {
		void *m = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, b->fd, 0);
		if (m == MAP_FAILED)
			return NULL;
		b->map = m;
	}
	*stride = b->stride[0];
	*map_data = b;
	return (uint8_t *)b->map + b->offset[0] + (size_t)y * b->stride[0] + (size_t)x * bpp(b->format);
}

EXPORT void gbm_bo_unmap(struct gbm_bo *b, void *map_data)
{
	NEXT(void, "gbm_bo_unmap", (struct gbm_bo *, void *));
	if (!ours_bo(b)) {
		if (real)
			real(b, map_data);
		return;
	}
	// kept mapped until the buffer goes
}
