// test_ctrl_pose.c: the rings of quest1_ctrl_pose.h with a writer and a reader at once, the prediction, and when the driver's next pose is due.
// Build: gcc -std=gnu11 -O2 -pthread test_ctrl_pose.c -o test_ctrl_pose -lm
#include "quest1_ctrl_pose.h"
#include "quest1_hmd_pose.h"

#include <pthread.h>
#include <stdio.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c) && fails++ < 20) \
			printf("%s:%d: %s\n", __FILE__, __LINE__, #c); \
	} while (0)

static struct q1_ctrl_poses t;
static int stop;

static void *writer(void *arg)
{
	(void)arg;
	for (int64_t i = 1; !__atomic_load_n(&stop, __ATOMIC_RELAXED); i++) {
		struct q1_ctrl_pose p;
		struct q1_frame_pose f;
		memset(&p, 0, sizeof(p));
		memset(&f, 0, sizeof(f));
		p.at_ns = i;
		for (int k = 0; k < 3; k++)
			p.pos[k] = p.vel[k] = p.dt[k] = (float)(i % 1000);
		f.frame = (uint64_t)i, f.at_ns = i;
		f.pos[2] = (float)(i % 1000);
		q1_ctrl_put(&t, 1, &p);
		q1_frame_put(&t, &f);
	}
	return NULL;
}

int main(void)
{
	{ // the head's pose is written for vrlink, and for the layer where no stream runs
		struct q1_hmd_pose h = {0};
		const int64_t now = 5000000000ll;
		CHECK(!q1_hmd_pose_wanted(&h, now));
		h.reader_ns = now - 900000000ll;
		CHECK(q1_hmd_pose_wanted(&h, now) && !q1_hmd_pose_wanted(&h, now + 200000000ll));
		h.layer_ns = now;
		CHECK(q1_hmd_pose_wanted(&h, now + 200000000ll) && !q1_hmd_pose_wanted(&h, now + 1100000000ll));
	}
	struct q1_ctrl_pose p;
	struct q1_frame_pose f;
	CHECK(!q1_ctrl_get(&t, 0, 0, &p) && !q1_frame_get(&t, 0, &f));
	pthread_t w;
	pthread_create(&w, NULL, writer, NULL);
	unsigned got = 0;
	int64_t last = 0;
	for (int i = 0; i < 2000000 || got < 1000; i++) {
		if (!q1_ctrl_get(&t, 1, (uint32_t)i % 3, &p))
			continue;
		got++;
		const float v = (float)(p.at_ns % 1000); // (never half of one pose and half of another)
		CHECK(p.pos[0] == v && p.pos[2] == v && p.vel[1] == v && p.dt[2] == v);
		if (i % 3 == 0) {
			CHECK(p.at_ns >= last);
			last = p.at_ns;
			if (q1_frame_get(&t, (uint64_t)p.at_ns, &f))
				CHECK(f.at_ns == p.at_ns && f.pos[2] == v);
		}
	}
	__atomic_store_n(&stop, 1, __ATOMIC_RELAXED);
	pthread_join(w, NULL);
	CHECK(!q1_ctrl_get(&t, 1, Q1_CTRL_RING - 1, &p));

	// a hand that turns at 2 rad/s about its own y axis and moves at 1 m/s, 50 ms on
	memset(&p, 0, sizeof(p));
	p.at_ns = 1000000000;
	p.q[0] = p.dq[0] = 1;
	p.vel[0] = 1, p.ang[1] = 2, p.dt[2] = -0.1f;
	float m[12];
	q1_ctrl_at(&p, p.at_ns + 50000000, m);
	CHECK(fabsf(m[0] - cosf(0.1f)) < 1e-5f && fabsf(m[2] - sinf(0.1f)) < 1e-5f);
	CHECK(fabsf(m[3] - (0.05f - 0.1f * sinf(0.1f))) < 1e-5f && fabsf(m[11] + 0.1f * cosf(0.1f)) < 1e-5f);
	q1_ctrl_at(&p, p.at_ns - 5000000, m); // (never back)
	CHECK(m[3] == 0);
	q1_ctrl_at(&p, p.at_ns + 5000000000, m); // (nor far ahead)
	CHECK(fabsf(m[3] - 0.1f) < 0.05f);

	// due: 90 a second with no reader; with one at 104 Hz, once each time and just before it
	memset(&t, 0, sizeof(t));
	const int64_t per = 11111111, step = 9640000;
	CHECK(q1_ctrl_next(&t, 5000000000, per) == 5000000000 + per && q1_ctrl_next(NULL, 7, per) == 7 + per);
	int64_t now = 5000000000, look = now + 3000000;
	unsigned poses = 0, looks = 0, late = 0;
	int64_t made = 0;
	while (looks < 1000) {
		t.reader_ns = look - step, t.next_ns = look;
		const int64_t at = q1_ctrl_next(&t, now, per) + 150000; // (woken a little late, 0.4 ms of work)
		while (look < at + 400000) {
			late += look - made > 2 * Q1_CTRL_BEFORE_NS;
			looks++;
			look += step;
			t.reader_ns = look - step, t.next_ns = look;
		}
		now = made = at + 400000;
		poses++;
	}
	CHECK(late <= 2 && poses >= looks - 2 && poses <= looks + 2);
	t.reader_ns = now - 200000000; // (it stopped)
	CHECK(q1_ctrl_next(&t, now, per) == now + per);
	// the layer draws a controller and its laser, not a tracked hand's: that one is not fixed in the hand
	CHECK(q1_ctrl_drawable(true, true, false) && !q1_ctrl_drawable(true, true, true));
	CHECK(!q1_ctrl_drawable(false, true, false) && !q1_ctrl_drawable(true, false, false));
	printf(fails ? "%d checks failed\n" : "ok\n", fails);
	return fails != 0;
}
