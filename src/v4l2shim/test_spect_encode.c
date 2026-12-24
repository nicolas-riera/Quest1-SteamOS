// test_spect_encode.c: quest1_v4l2.c's encoder with Monado's pictures, against a made-up driver and Monado's side of the socket: which buffers
// the driver is given, what Steam sees of it, and what happens when the driver refuses. Exits 0 when every check passes. Built and run by
// tests/test_native.py.
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "quest1_spect_proto.h"
#undef SPECT_SOCKET
#define SPECT_SOCKET sock_path
static char sock_path[100];

static long (*const real_syscall)(long, ...) = syscall;
static long test_syscall(long n, ...);
#define syscall test_syscall
#include "quest1_v4l2.c"
#undef syscall

#include "../monado/src/xrt/compositor/main/quest1_spect_pool.h"

// the decoder's half of the library
struct q1dec *q1dec_find(int fd) { (void)fd; return NULL; }
struct q1dec *q1dec_adopt(int fd) { (void)fd; return NULL; }
int q1dec_ioctl(struct q1dec *d, unsigned long req, void *arg) { (void)d, (void)req, (void)arg; return -1; }
void *q1dec_mmap(struct q1dec *d, void *a, size_t l, int p, int f, off_t o) { (void)d, (void)a, (void)l, (void)p, (void)f, (void)o; return MAP_FAILED; }
void q1dec_closing(struct q1dec *d) { (void)d; }
int q1dec_close_async(struct q1dec *d, int fd) { (void)d, (void)fd; return 0; }
void q1dec_forget(struct q1dec *d) { (void)d; }
int q1dec_poll(struct q1dec *d, struct pollfd *p, int t) { (void)d, (void)p, (void)t; return -1; }
void q1dec_epoll_ctl(struct q1dec *d, int e, int op, const struct epoll_event *ev) { (void)d, (void)e, (void)op, (void)ev; }
int q1dec_epoll_events(int e, struct epoll_event *ev, int n) { (void)e, (void)ev; return n; }
void q1vr_fd_closed(int fd) { (void)fd; }

static int fails;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
			fails++; \
		} \
	} while (0)

#define DRV 900
#define ION 901
// the driver: raw frames only
static struct {
	uint32_t most, prepare_fails_from;
	uint32_t count, prepared, queued;
	int first; // the frame's first byte, as the encoder would read it
	int fd;
} drv;

static long driver(unsigned long req, void *arg)
{
	struct v4l2_buffer *b = arg;
	switch (req) {
	case VIDIOC_REQBUFS: {
		struct v4l2_requestbuffers *rb = arg;
		if (rb->count > drv.most) {
			errno = EINVAL;
			return -1;
		}
		drv.count = rb->count;
		drv.prepared = 0;
		return 0;
	}
	case VIDIOC_PREPARE_BUF:
		if (b->index >= drv.prepare_fails_from) {
			errno = EIO;
			return -1;
		}
		CHECK(b->index == drv.prepared && b->memory == V4L2_MEMORY_USERPTR);
		drv.prepared++;
		return 0;
	case VIDIOC_QBUF: {
		CHECK(drv.count && drv.prepared == drv.count && b->index < drv.count);
		CHECK(b->m.planes[0].bytesused <= b->m.planes[0].length);
		drv.queued = b->index;
		drv.fd = (int)b->m.planes[0].reserved[0];
		uint8_t *m = (uint8_t *)real_syscall(SYS_mmap, NULL, 4096, PROT_READ, MAP_SHARED, drv.fd, 0);
		drv.first = m[0];
		munmap(m, 4096);
		return 0;
	}
	case VIDIOC_DQBUF:
		b->index = drv.queued;
		return 0;
	}
	return 0;
}

static long test_syscall(long n, ...)
{
	long a[6];
	va_list ap;
	va_start(ap, n);
	for (int i = 0; i < 6; i++)
		a[i] = va_arg(ap, long);
	va_end(ap);
	if (n == SYS_ioctl && (int)a[0] == DRV)
		return driver((unsigned long)a[1], (void *)a[2]);
	if (n == SYS_ioctl && (int)a[0] == ION) {
		static int last;
		if ((unsigned long)a[1] == ION_IOC_ALLOC) {
			last = memfd_create("ion", 0);
			return ftruncate(last, (off_t)((struct ion_allocation_data *)a[2])->len);
		}
		if ((unsigned long)a[1] == ION_IOC_SHARE)
			((struct ion_fd_data *)a[2])->fd = last;
		return 0;
	}
	return real_syscall(n, a[0], a[1], a[2], a[3], a[4], a[5]);
}

// Monado: draws a picture of its number whenever a buffer is free, `stop` pictures in all
static struct {
	int listen_fd, stop, drawn;
	uint8_t *map[SPECT_POOL];
	int fds[SPECT_POOL];
	struct spect_msg shape;
} mon;

static void *monado(void *arg)
{
	(void)arg;
	struct spect_pool p;
	spect_pool_init(&p);
	p.sock = accept(mon.listen_fd, NULL, NULL);
	for (;;) {
		struct pollfd f = {.fd = p.sock, .events = POLLIN};
		q1_sys_poll(&f, 1, 5);
		enum spect_pool_event e = spect_pool_read(&p);
		if (e == SPECT_POOL_GONE)
			break;
		if (e == SPECT_POOL_HELLO) {
			mon.shape = p.shape;
			for (int k = 0; k < SPECT_POOL; k++) {
				mon.fds[k] = memfd_create("ahb", MFD_CLOEXEC);
				CHECK(ftruncate(mon.fds[k], p.shape.bytes + 4096) == 0);
				mon.map[k] = (uint8_t *)real_syscall(SYS_mmap, NULL, 4096, PROT_WRITE, MAP_SHARED, mon.fds[k], 0);
			}
			CHECK(spect_shape_ok(&p.shape, 1280, 720) && spect_pool_give(&p, mon.fds));
		}
		int k = mon.drawn < mon.stop ? spect_pool_take(&p) : -1;
		if (k >= 0) {
			mon.map[k][0] = (uint8_t)++mon.drawn;
			spect_pool_done(&p, k, true);
		}
	}
	for (int k = 0; k < SPECT_POOL && mon.map[k]; k++) {
		munmap(mon.map[k], 4096);
		close(mon.fds[k]);
		mon.map[k] = NULL;
	}
	spect_pool_drop(&p);
	return NULL;
}

static int open_fds(void)
{
	int n = 0;
	for (int fd = 0; fd < 256; fd++)
		n += fcntl(fd, F_GETFD) >= 0;
	return n;
}

static struct enc *encoder(void)
{
	struct enc *e = calloc(1, sizeof(*e));
	e->fd = DRV;
	e->ion = ION;
	q1_spect_init(&e->sp, q1_sys_poll);
	CHECK(layout(e, V4L2_PIX_FMT_NV12, 1280, 720));
	return e;
}

//! One frame as Steam does it: true when Steam got its own buffer back
static bool frame(struct enc *e, uint32_t i)
{
	struct v4l2_plane p = {0};
	struct v4l2_buffer b = {.index = i, .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, .memory = V4L2_MEMORY_MMAP, .m.planes = &p, .length = 1};
	quest1_v4l2_spectator();
	if (qbuf(e, &b) < 0)
		return false;
	struct v4l2_buffer d = {.type = b.type, .memory = b.memory, .m.planes = &p, .length = 1};
	return dqbuf(e, &d) == 0 && d.index == i;
}

int main(void)
{
	snprintf(sock_path, sizeof(sock_path), "/tmp/q1spect.%d", (int)getpid());
	const int before = open_fds();
	for (int way = 0; way < 4; way++) {
		// 0: the driver takes them all; 1: no more buffers than Steam's; 2: it does not register Monado's; 3: no Monado
		drv = (typeof(drv)){.most = way == 1 ? 4 : 32, .prepare_fails_from = way == 2 ? 4 : 32};
		mon.stop = way == 0 ? 3 : 0, mon.drawn = 0;
		pthread_t t;
		if (way < 3) {
			struct sockaddr_un a = {.sun_family = AF_UNIX};
			strcpy(a.sun_path, sock_path);
			unlink(sock_path);
			mon.listen_fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
			CHECK(bind(mon.listen_fd, (struct sockaddr *)&a, sizeof(a)) == 0 && listen(mon.listen_fd, 1) == 0);
			pthread_create(&t, NULL, monado, NULL);
		}
		struct enc *e = encoder();
		struct v4l2_requestbuffers rb = {.count = 4, .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, .memory = V4L2_MEMORY_MMAP};
		quest1_v4l2_spectator();
		CHECK(reqbufs(e, &rb) == 0 && rb.count == 4 && e->count[OUT] == 4);
		CHECK(drv.count == (way == 0 ? 8u : 4u) && drv.prepared == drv.count && e->sp.n == (way == 0 ? 4u : 0u));
		if (way == 0) {
			CHECK(mon.shape.stride == 1280 && mon.shape.uv_row == 736 && mon.shape.bytes == e->frame);
			int seen = 0;
			for (uint32_t i = 0; i < 12; i++) {
				CHECK(frame(e, i % 4));
				CHECK(drv.queued >= 4 && drv.first >= seen); // Monado's own memory, never an older picture
				seen = drv.first;
			}
			CHECK(seen == 3);
		} else {
			CHECK(frame(e, 1) && drv.queued == 1 && drv.first == 38); // no picture: dark blue, in Steam's
		}
		free_bufs(e, OUT);
		free(e);
		if (way < 3) {
			pthread_join(t, NULL);
			close(mon.listen_fd);
			unlink(sock_path);
		}
	}
	CHECK(open_fds() == before);
	printf("the encoder with Monado's pictures: %s\n", fails ? "FAILED" : "ok");
	return fails != 0;
}
