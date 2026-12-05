// test_vdec_poll: a decoder client that waits with poll() (the VA driver's order of calls, src/vaapi), through
// libquest1_v4l2.so: OUTPUT and CAPTURE formats set, SOURCE_CHANGE subscribed, packets queued, then a poll() for
// POLLPRI. Reports how long after the first packet the SOURCE_CHANGE was seen.
//
//   LD_PRELOAD=libquest1_v4l2.so test_vdec_poll stream.264 [late]
// "late": the client looks at the decoder only 1.5 s after its packets (busy elsewhere while the library learns the
// stream's size): the library takes the driver's events itself, and the client must still be woken for its
// SOURCE_CHANGE (2026-12-05: it never was, and YouTube's quality changes in Chromium stopped the video).
// H.264 Annex-B, one slice per picture, no B-frames:
// ffmpeg -f lavfi -i testsrc2=size=1280x720:rate=30 -t 2 -c:v libx264 -bf 0 -g 30 -f h264 stream.264
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define NOUT 8

static double now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

// the end of the access unit that starts at p: after its first picture's slice (NAL types 1 and 5)
static size_t access_unit(const uint8_t *p, size_t n)
{
	int pic = 0;
	for (size_t i = 0; i + 3 < n; i++) {
		if (p[i] || p[i + 1] || p[i + 2] != 1)
			continue;
		if (pic)
			return i && !p[i - 1] ? i - 1 : i; // (a 4-byte start code belongs to the next one)
		unsigned t = p[i + 3] & 31;
		pic = t == 1 || t == 5;
		i += 3;
	}
	return n;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: test_vdec_poll stream.264 [late]\n");
		return 2;
	}
	int late = argc > 2 && !strcmp(argv[2], "late");
	int sf = open(argv[1], O_RDONLY);
	struct stat st;
	if (sf < 0 || fstat(sf, &st) < 0) {
		perror(argv[1]);
		return 2;
	}
	uint8_t *s = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, sf, 0);
	int fd = open("/dev/video32", O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (s == MAP_FAILED || fd < 0) {
		perror("stream or /dev/video32");
		return 2;
	}
	struct v4l2_format f = {.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE};
	f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_H264;
	f.fmt.pix_mp.width = 1280;
	f.fmt.pix_mp.height = 720;
	f.fmt.pix_mp.num_planes = 1;
	f.fmt.pix_mp.plane_fmt[0].sizeimage = 512 * 1024;
	struct v4l2_format fc = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE};
	fc.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12;
	fc.fmt.pix_mp.width = 1280;
	fc.fmt.pix_mp.height = 720;
	fc.fmt.pix_mp.num_planes = 1;
	struct v4l2_control order = {.id = V4L2_CID_MPEG_VIDEO_DEC_DISPLAY_DELAY_ENABLE, .value = 1};
	struct v4l2_event_subscription sub = {.type = V4L2_EVENT_SOURCE_CHANGE};
	struct v4l2_requestbuffers rb = {.count = NOUT, .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, .memory = V4L2_MEMORY_MMAP};
	if (ioctl(fd, VIDIOC_S_FMT, &f) < 0 || ioctl(fd, VIDIOC_S_CTRL, &order) < 0 || ioctl(fd, VIDIOC_S_FMT, &fc) < 0 ||
	    ioctl(fd, VIDIOC_SUBSCRIBE_EVENT, &sub) < 0 || ioctl(fd, VIDIOC_REQBUFS, &rb) < 0 || rb.count < 2) {
		perror("decoder setup");
		return 1;
	}
	size_t off = 0;
	unsigned queued = 0;
	double t0 = 0;
	for (uint32_t i = 0; i < rb.count && i < NOUT && off < (size_t)st.st_size; i++) {
		struct v4l2_plane pl[1] = {0};
		struct v4l2_buffer b = {.index = i, .type = rb.type, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = pl};
		if (ioctl(fd, VIDIOC_QUERYBUF, &b) < 0)
			break;
		uint8_t *m = mmap(NULL, pl[0].length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, pl[0].m.mem_offset);
		size_t n = access_unit(s + off, (size_t)st.st_size - off);
		if (m == MAP_FAILED || n > pl[0].length)
			break;
		memcpy(m, s + off, n);
		off += n;
		pl[0].bytesused = (uint32_t)n;
		b.timestamp.tv_usec = i;
		if (ioctl(fd, VIDIOC_QBUF, &b) < 0) {
			perror("QBUF");
			return 1;
		}
		if (!queued++) {
			int t = rb.type;
			t0 = now_ms();
			if (ioctl(fd, VIDIOC_STREAMON, &t) < 0) {
				perror("STREAMON");
				return 1;
			}
		}
	}
	printf("%u packets queued\n", queued);
	if (late)
		usleep(1500 * 1000);
	for (;;) {
		struct pollfd p = {.fd = fd, .events = POLLIN | POLLOUT | POLLPRI};
		int r = poll(&p, 1, 100);
		double t = now_ms() - t0;
		if (r > 0 && (p.revents & POLLPRI)) {
			struct v4l2_event ev;
			int e = ioctl(fd, VIDIOC_DQEVENT, &ev);
			printf("POLLPRI %.0f ms after the first packet: DQEVENT %s\n", t,
			       e == 0 ? (ev.type == V4L2_EVENT_SOURCE_CHANGE ? "SOURCE_CHANGE" : "another event") : strerror(errno));
			if (e == 0 && ev.type == V4L2_EVENT_SOURCE_CHANGE) {
				struct v4l2_format g = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE};
				if (ioctl(fd, VIDIOC_G_FMT, &g) == 0)
					printf("stream %ux%u: ok\n", g.fmt.pix_mp.width, g.fmt.pix_mp.height);
				close(fd);
				return 0;
			}
		}
		if (r > 0 && !(p.revents & POLLPRI))
			usleep(5000); // (POLLERR while CAPTURE has no buffer: not an event)
		if (t > (late ? 3500 : 2000)) {
			struct v4l2_event ev;
			int e = ioctl(fd, VIDIOC_DQEVENT, &ev);
			printf("FAIL: no POLLPRI %.0f ms after the first packet (a DQEVENT now: %s)\n", t,
			       e == 0 ? "an event was waiting" : strerror(errno));
			close(fd);
			return 1;
		}
	}
}
