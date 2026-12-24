// headplay.c: a head of headrec.py's played in place of the real one, for the whole headset: Monado, SteamVR, the PC of a stream. The
// headset lies still, nobody wears it (test only). As root on the headset, next to src/q1track/q1track_shm.h:
//   gcc -O2 -o headplay headplay.c -lm && ./headplay headrec.txt SECONDS
// q1trackd goes on writing the file it made; this one takes its name meanwhile, a copy with the head replaced at each of its updates, at
// the real pose's times: the readers open the file of that name again when it is another one (Monado: only when it starts, restart it
// after "playing" and at the end). At the end, or killed by a signal, the real one gets its name back. The controllers stay where they are, and
// their vibrations do not reach them.
#include <math.h>
#include <stddef.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "q1track_shm.h"

#define REAL Q1TRACK_SHM_PATH ".real"
#define MAX 400000

static volatile sig_atomic_t stop;
static void on_signal(int s) { (void)s; stop = 1; }

struct sample { double t; float q[4], w[3], p[3], v[3]; };
static struct sample *s;

static void rot(const float q[4], const float v[3], float o[3])
{
	const float c[3] = {q[1] * v[2] - q[2] * v[1], q[2] * v[0] - q[0] * v[2], q[0] * v[1] - q[1] * v[0]};
	const float d[3] = {q[1] * c[2] - q[2] * c[1], q[2] * c[0] - q[0] * c[2], q[0] * c[1] - q[1] * c[0]};
	for (int i = 0; i < 3; i++)
		o[i] = v[i] + 2 * (q[3] * c[i] + d[i]);
}

static void mul(const float a[4], const float b[4], float o[4])
{
	o[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
	o[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
	o[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
	o[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}

int main(int argc, char **argv)
{
	if (argc < 3)
		return 2;
	int n = 0;
	s = calloc(MAX, sizeof(*s));
	FILE *f = fopen(argv[1], "r");
	char l[512];
	while (f && n < MAX && fgets(l, sizeof(l), f)) {
		struct sample *e = &s[n];
		n += sscanf(l, "%lf %f %f %f %f %f %f %f %f %f %f %f %f %f", &e->t, &e->q[0], &e->q[1], &e->q[2], &e->q[3], &e->w[0], &e->w[1],
		            &e->w[2], &e->p[0], &e->p[1], &e->p[2], &e->v[0], &e->v[1], &e->v[2]) == 14;
	}
	if (n < 2 || access(REAL, F_OK) == 0) {
		fprintf(stderr, "headplay: no head in %s, or another one plays\n", argv[1]);
		return 1;
	}
	const int rfd = open(Q1TRACK_SHM_PATH, O_RDONLY), wfd = open(Q1TRACK_SHM_PATH ".play", O_RDWR | O_CREAT | O_TRUNC, 0644);
	if (rfd < 0 || wfd < 0 || ftruncate(wfd, 4096))
		return 1;
	const struct q1track_shm *r = mmap(NULL, sizeof(*r), PROT_READ, MAP_SHARED, rfd, 0);
	struct q1track_shm *w = mmap(NULL, sizeof(*w), PROT_READ | PROT_WRITE, MAP_SHARED, wfd, 0);
	if (r == MAP_FAILED || w == MAP_FAILED)
		return 1;
	signal(SIGINT, on_signal), signal(SIGTERM, on_signal), signal(SIGHUP, on_signal);
	struct sched_param sp = {.sched_priority = 45};
	sched_setscheduler(0, SCHED_FIFO, &sp);

	struct q1track_shm c;
	uint32_t last = 0, seq = 0;
	int64_t t0 = 0;
	float turn[4] = {0, 0, 0, 1}, at[3] = {0};
	int k = 0;
	double loop = -1;
	while (!stop) {
		const uint32_t a = r->seq;
		if (a & 1 || a == last) {
			nanosleep(&(struct timespec){0, 150000}, NULL);
			continue;
		}
		__sync_synchronize();
		memcpy(&c, (const void *)r, sizeof(c));
		__sync_synchronize();
		if (r->seq != a)
			continue;
		last = a;
		if (!t0) { // the played head starts where the real one is, turned as it is about the vertical, and upright
			t0 = c.head.sample_ns;
			const float ahead[3] = {0, 0, -1};
			float h[3], g[3];
			rot(c.head.orientation, ahead, h), rot(s[0].q, ahead, g);
			const float y = atan2f(-h[0], -h[2]) - atan2f(-g[0], -g[2]);
			turn[1] = sinf(y / 2), turn[3] = cosf(y / 2);
			memcpy(at, c.head.position, sizeof(at));
		}
		const double el = (double)(c.head.sample_ns - t0), span = s[n - 1].t - s[0].t;
		if (el > atof(argv[2]) * 1e9)
			break;
		const double t = s[0].t + fmod(el, span);
		if (floor(el / span) != loop)
			loop = floor(el / span), k = 0;
		while (k < n - 2 && s[k + 1].t <= t)
			k++;
		const struct sample *e = &s[k], *g = &s[k + 1];
		const float u = (float)fmin(1, fmax(0, (t - e->t) / (g->t - e->t)));
		float q[4], p[3], v[3], len = 0, dot = 0;
		for (int i = 0; i < 4; i++)
			dot += e->q[i] * g->q[i];
		for (int i = 0; i < 4; i++)
			q[i] = e->q[i] * (1 - u) + (dot < 0 ? -g->q[i] : g->q[i]) * u, len += q[i] * q[i];
		for (int i = 0; i < 4; i++)
			q[i] /= sqrtf(len);
		mul(turn, q, c.head.orientation);
		for (int i = 0; i < 3; i++) {
			p[i] = e->p[i] + (g->p[i] - e->p[i]) * u - s[0].p[i];
			v[i] = e->v[i] + (g->v[i] - e->v[i]) * u;
			c.head.angular_velocity[i] = e->w[i] + (g->w[i] - e->w[i]) * u;
			c.head.angular_acceleration[i] = c.head.linear_acceleration[i] = 0;
		}
		rot(turn, p, c.head.position), rot(turn, v, c.head.linear_velocity);
		for (int i = 0; i < 3; i++)
			c.head.position[i] += at[i];
		c.seq = seq + 1;
		w->seq = seq + 1;
		__sync_synchronize();
		memcpy((void *)w, &c, offsetof(struct q1track_shm, haptic_seq));
		memcpy(&w->room_state, &c.room_state, sizeof(c) - offsetof(struct q1track_shm, room_state));
		__sync_synchronize();
		w->seq = seq += 2;
		if (seq == 2) {
			if (rename(Q1TRACK_SHM_PATH, REAL) || rename(Q1TRACK_SHM_PATH ".play", Q1TRACK_SHM_PATH))
				break;
			printf("playing\n"), fflush(stdout);
		}
	}
	rename(REAL, Q1TRACK_SHM_PATH);
	printf("the real head is back\n");
	return 0;
}
