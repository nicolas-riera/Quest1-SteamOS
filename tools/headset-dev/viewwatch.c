// viewwatch: Steam Link VR's foveated insets as the shim publishes them (/dev/shm/quest1-vrlink-views, quest1_views.h
// q1_views), one line each time they change: the time (CLOCK_MONOTONIC, ms), then per eye its wide view and its inset
// in the atlas. Read-only. Build on the headset: gcc -O2 -I<repo>/src/vklayer-steamvr -o viewwatch viewwatch.c
// Run during a stream: ./viewwatch SECONDS
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "quest1_views.h"
int main(int argc, char **argv)
{
	double secs = argc > 1 ? atof(argv[1]) : 10;
	int fd = open(Q1_VIEWS_PATH, O_RDONLY);
	const struct q1_views *v = mmap(NULL, sizeof(*v), PROT_READ, MAP_SHARED, fd, 0);
	if (fd < 0 || v == MAP_FAILED)
		return 1;
	struct q1_views last;
	memset(&last, 0xff, sizeof(last));
	struct timespec t0, t;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (;;) {
		clock_gettime(CLOCK_MONOTONIC, &t);
		if (t.tv_sec - t0.tv_sec > secs)
			break;
		struct q1_views c;
		memcpy(&c, (const void *)v, sizeof(c));
		if (!(c.seq & 1) && (c.eyes != last.eyes || memcmp(c.wide, last.wide, sizeof(c.wide)) || memcmp(c.inset, last.inset, sizeof(c.inset)))) {
			printf("%.3f eyes %u wide0 %.4f %.4f %.4f %.4f inset0 %.4f %.4f %.4f %.4f wide1 %.4f %.4f %.4f %.4f inset1 %.4f %.4f %.4f %.4f\n",
			       t.tv_sec * 1e3 + t.tv_nsec / 1e6, c.eyes, c.wide[0][0], c.wide[0][1], c.wide[0][2], c.wide[0][3], c.inset[0][0],
			       c.inset[0][1], c.inset[0][2], c.inset[0][3], c.wide[1][0], c.wide[1][1], c.wide[1][2], c.wide[1][3],
			       c.inset[1][0], c.inset[1][1], c.inset[1][2], c.inset[1][3]);
			fflush(stdout);
			last = c;
		}
		usleep(500);
	}
	return 0;
}
