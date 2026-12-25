// Unit test of quest1_pose_age.h, Monado's side and driver_quest1's: a slip of a whole period is made up for at once and not
// twice, the usual scatter tells the driver nothing sooner than every 2 s, and frames whose path comes and goes by a period, as
// in a loaded game, get no steps from the prediction on top of the path's own.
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
	double period, wait;         //!< ms: the panels', and from Monado's report to the driver having it
	double path, predict, to;    //!< ms: pose to panels, and what the driver predicts, on its way there
	double sent[8];              //!< the prediction each frame was made with
	double told, due;            //!< on its way to the driver, and when it is there (0: nothing)
	double slow;                 //!< when the 2 s are over
	int tick, fast;
	double worst, low, high, step; //!< of the last run: the error, the prediction, its longest step in a frame
};

static struct world
world(double period, double wait)
{
	struct world w = {.period = period, .wait = wait, .path = 53, .predict = 53, .to = 53, .slow = 2000};
	for (int i = 0; i < 8; i++) {
		w.sent[i] = 53;
	}
	return w;
}

//! `ms` of frames. Returns the time until the error stays small
static double
run(struct world *w, double ms)
{
	double settled = 0;
	w->worst = w->step = 0;
	w->low = w->high = w->predict;
	const int frames = (int)(ms / w->period);
	for (int i = 0; i < frames; i++, w->tick++) {
		const double now = w->tick * w->period;
		if (w->due > 0 && now >= w->due) {
			w->to = q1_pose_predict_to(w->predict, w->told);
			w->due = 0;
		}
		const double before = w->predict;
		w->predict = q1_pose_predict_glide(w->predict, w->to, w->period);
		const double step = w->predict > before ? w->predict - before : before - w->predict;
		w->step = step > w->step ? step : w->step;
		w->low = w->predict < w->low ? w->predict : w->low;
		w->high = w->predict > w->high ? w->predict : w->high;
		w->sent[w->tick % 8] = w->predict;
		const double scatter = (w->tick % 7) - 3;
		const double age = w->path - w->sent[(w->tick + 8 - PIPE) % 8] + scatter;
		double r;
		bool tell = q1_pose_age_add(&w->a, (int64_t)(now * 1e6), age, &r);
		w->fast += tell;
		if (!tell && now >= w->slow) {
			w->slow = now + 2000;
			tell = q1_pose_age_slow(&w->a, &r);
		}
		if (tell) {
			w->told = r;
			w->due = now + w->wait;
		}
		const double err = age - scatter;
		if (err > 2.5 || err < -2.5) {
			settled = (i + 1) * w->period;
		}
		w->worst = err > w->worst ? err : -err > w->worst ? -err : w->worst;
	}
	return settled;
}

//! The path comes and goes by a period: `away` ms of every `every`
static void
come_and_go(double period, double every, double away)
{
	struct world w = world(period, 120);
	for (int i = 0; i < 60; i++) {
		w.path = 53;
		run(&w, every - away);
		CHECK(w.step <= 1.2 && w.low > 53 - period - 2.5 && w.high < 53 + 2 * period);
		w.path = 53 + period;
		run(&w, away);
		CHECK(w.step <= 1.2 && w.low > 53 - period - 2.5 && w.high < 53 + 2 * period);
	}
	// at rest again, whatever was on its way
	w.path = 53;
	CHECK(run(&w, 10000) < 1500);
	CHECK(w.predict > 51.5 && w.predict < 54.5);
}

int
main(void)
{
	static const double periods[] = {13.924, 11.139, 9.640}; // 72, 90, 104 Hz
	for (unsigned p = 0; p < 3; p++) {
		const double period = periods[p];
		for (double wait = 10; wait <= 240; wait += 23) {
			struct world w = world(period, wait);
			// nothing happens: nothing is told early, nothing moves
			CHECK(run(&w, 20000) == 0 && w.fast == 0);

			// the frames slip by a period, and back: 0.3 to 0.7 s each, and never past it. Up to 1 s when the 12 frames of
			// the first report were from before it and after
			for (int back = 0; back < 2; back++) {
				const int told = w.fast;
				w.path += back ? -period : period;
				CHECK(run(&w, 20000) < 1000);
				CHECK(w.worst < period + 1);
				CHECK(w.predict > w.path - 1.5 && w.predict < w.path + 1.5);
				CHECK(w.fast >= told + 1 && w.fast <= told + 2);
				CHECK(w.step <= 1.2);
			}
		}
		come_and_go(period, 2000, 200);
		come_and_go(period, 2000, 400);
		come_and_go(period, 2000, 1000);
		come_and_go(period, 3500, 1750);
		come_and_go(period, 1000, 500);
	}

	// after a time without frames the prediction is there at once, and it stays where the path can be
	CHECK(q1_pose_predict_glide(50, 64, 1000) == 64 && q1_pose_predict_glide(50, 64, -5) == 50);
	CHECK(q1_pose_predict_to(85, 14) == 90 && q1_pose_predict_to(25, -14) == 20 && q1_pose_predict_to(50, 4) == 52);

	// the first frames after a wake, far too old: not a slip
	struct q1_pose_age a = {0};
	double r = 0;
	for (int i = 0; i < 6; i++) {
		CHECK(!q1_pose_age_add(&a, i * 13900000ll, 310 - i * 50, &r));
	}
	for (int i = 0; i < 100; i++) {
		CHECK(!q1_pose_age_add(&a, (i + 6) * 13900000ll, i % 7 - 3, &r));
	}

	if (fails == 0) {
		printf("ok\n");
	}
	return fails != 0;
}
