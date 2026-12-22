// Unit test of quest1_pose_age.h with driver_quest1's side of it (ReadPoseAge): a slip of a whole period is made up for
// at once and not twice, and the usual scatter tells the driver nothing sooner than every 2 s.
// Build: gcc -std=gnu11 -O2 test_pose_age.c -o test_pose_age
#include "quest1_pose_age.h"

#include <stdio.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

#define PIPE 5 // frames from the pose to the panels

struct world
{
	struct q1_pose_age a;
	double path, predict; //!< ms: pose to panels, and what the driver predicts
	double sent[64];      //!< the prediction each frame was made with
	double told;          //!< on its way to the driver
	int tick, arrives, fast;
	double worst; //!< of the last run
};

//! `frames` ticks; `delay`: frames from Monado's report to the driver using it. Returns the ticks until the error stays small
static int
run(struct world *w, int frames, int delay)
{
	int settled = 0;
	w->worst = 0;
	for (int i = 0; i < frames; i++, w->tick++) {
		if (w->arrives > 0 && --w->arrives == 0) {
			// driver_quest1_hmd.cpp ReadPoseAge
			w->predict += (w->told > 5 || w->told < -5 ? 1.0 : 0.5) * w->told;
		}
		w->sent[w->tick % 64] = w->predict;
		const double scatter = (w->tick % 7) - 3;
		const double age = w->path - w->sent[(w->tick + 64 - PIPE) % 64] + scatter;
		double r;
		bool tell = q1_pose_age_add(&w->a, age, &r);
		w->fast += tell;
		if (!tell && w->tick % 144 == 143) {
			tell = q1_pose_age_slow(&w->a, &r);
		}
		if (tell) {
			w->told = r;
			w->arrives = delay;
		}
		const double err = age - scatter;
		if (err > 2.5 || err < -2.5) {
			settled = i + 1;
		}
		w->worst = err > w->worst ? err : -err > w->worst ? -err : w->worst;
	}
	return settled;
}

int
main(void)
{
	for (int delay = 1; delay <= 17; delay += 4) { // 0 to 228 ms
		struct world w = {.path = 53, .predict = 53};
		for (int i = 0; i < 64; i++) {
			w.sent[i] = 53;
		}
		// nothing happens: nothing is told early, nothing moves
		CHECK(run(&w, 1440, delay) == 0 && w.fast == 0);

		// the frames slip by a period, and back: half a second each, and never past it
		for (int back = 0; back < 2; back++) {
			w.path += back ? -13.9 : 13.9;
			CHECK(run(&w, 20 * 72, delay) <= 40);
			CHECK(w.worst < 14.5);
			CHECK(w.predict > w.path - 1.5 && w.predict < w.path + 1.5);
		}
		CHECK(w.fast >= 2 && w.fast <= 4);
	}

	// the first frames after a wake, far too old: not a slip
	struct q1_pose_age a = {0};
	double r = 0;
	for (int i = 0; i < 6; i++) {
		CHECK(!q1_pose_age_add(&a, 310 - i * 50, &r));
	}
	for (int i = 0; i < 100; i++) {
		CHECK(!q1_pose_age_add(&a, i % 7 - 3, &r));
	}

	if (fails == 0) {
		printf("ok\n");
	}
	return fails != 0;
}
