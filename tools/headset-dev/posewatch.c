// posewatch: vrlink's submits as the shim publishes them (/dev/shm/quest1-vrlink-poses, quest1_views.h q1_poses), one
// line each: the time since the start, the gap since the last submit, the frame buffer, the head's yaw, pitch and
// position. A frame buffer submitted again with no other in between is marked: a picture shown again under another
// pose. Read-only. Build on the headset: gcc -O2 -o posewatch posewatch.c -lm (-I to src/vklayer-steamvr).
// Run as root during a Steam Link VR stream: ./posewatch SECONDS
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "quest1_views.h"

static uint64_t now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec;
}

int main(int argc, char **argv)
{
	double secs = argc > 1 ? atof(argv[1]) : 10;
	int fd = open(Q1_POSES_PATH, O_RDONLY);
	if (fd < 0) {
		perror(Q1_POSES_PATH);
		return 1;
	}
	const struct q1_poses *p = mmap(NULL, sizeof(*p), PROT_READ, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED) {
		perror("mmap");
		return 1;
	}
	uint32_t seen = __atomic_load_n(&p->n, __ATOMIC_ACQUIRE);
	uint64_t t0 = now_ns(), last_t = 0;
	printf("t0 %.1f ms (CLOCK_MONOTONIC)\n", (double)t0 / 1e6);
	fflush(stdout);
	int32_t last_frame = -1;
	while (now_ns() - t0 < (uint64_t)(secs * 1e9)) {
		uint32_t n = __atomic_load_n(&p->n, __ATOMIC_ACQUIRE);
		for (; seen != n; seen++) {
			if (n - seen > Q1_POSES - 2) { // fell behind
				printf("(skipped %u submits)\n", n - seen);
				seen = n - 1;
			}
			const __typeof__(p->p[0]) *e = &p->p[seen % Q1_POSES];
			if (__atomic_load_n(&e->seq, __ATOMIC_ACQUIRE) != seen + 1)
				continue;
			uint64_t t = e->t_ns;
			int32_t f = e->frame;
			float m[12];
			for (int i = 0; i < 12; i++)
				m[i] = e->pose[i];
			// forward is -Z of the head: (-m[0][2], -m[1][2], -m[2][2])
			double fx = -m[2], fy = -m[6], fz = -m[10];
			double yaw = atan2(fx, -fz) * 180 / M_PI, pitch = asin(fy) * 180 / M_PI;
			printf("%9.1f %+7.1f f%-2d %s yaw %8.3f pitch %7.3f pos %7.4f %7.4f %7.4f\n",
			       (double)(t - t0) / 1e6, last_t ? (double)(t - last_t) / 1e6 : 0.0, f,
			       f == last_frame ? "AGAIN" : "     ", yaw, pitch, m[3], m[7], m[11]);
			last_t = t;
			last_frame = f;
		}
		usleep(500);
	}
	return 0;
}
