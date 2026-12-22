// Unit test of quest1_frame_queue.h: a frame left waiting by one late frame is skipped once the frames come steadily, and
// ever more rarely when the queue keeps coming back.
// Build: gcc -std=gnu11 -O2 test_frame_queue.c -o test_frame_queue
#include "quest1_frame_queue.h"

#include <stdio.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

#define MS(x) ((int64_t)((x)*1e6))

//! Monado's side: a frame a period at `phase`, one waiting or not; returns the ticks until a skip, -1 none in `n`
static int
run(struct q1_frame_queue *q, bool *waiting, double phase, int n)
{
	for (int i = 0; i < n; i++) {
		q1_frame_queue_came(q, MS(phase));
		if (q1_frame_queue_tick(q, *waiting)) {
			*waiting = false;
			return i + 1;
		}
	}
	return -1;
}

int
main(void)
{
	struct q1_frame_queue q = {0};
	bool waiting = false;

	// no queue: nothing is ever skipped
	CHECK(run(&q, &waiting, 8, 20000) == -1);

	// one late frame leaves a queue behind; the frames come as usual (6 to 10 ms after the tick): gone within a second
	waiting = true;
	q1_frame_queue_came(&q, MS(13.5));
	int t = run(&q, &waiting, 9, 1000);
	CHECK(t > 0 && t <= 73);
	CHECK(run(&q, &waiting, 9, 1000) == -1);

	// frames close to a tick on either side: the queue is what keeps them from being skipped and repeated
	const double close[] = {0.3, 1.9, 13.4, 13.8};
	for (unsigned i = 0; i < sizeof(close) / sizeof(close[0]); i++) {
		waiting = true;
		CHECK(run(&q, &waiting, close[i], 10000) == -1);
	}
	// one such frame in 20 is enough
	for (int s = 0; s < 200; s++) {
		q1_frame_queue_came(&q, MS(13.4));
		CHECK(run(&q, &waiting, 9, 19) == -1);
	}
	// what was measured after a wake: 10 +- 1 ms, and one frame in 72 too close to the tick: gone within two seconds
	q = (struct q1_frame_queue){0};
	waiting = true;
	t = 0;
	for (int i = 0; waiting && i < 1000; i++, t++) {
		q1_frame_queue_came(&q, MS(i % 72 == 71 ? 13.6 : 9 + i % 3));
		waiting = !q1_frame_queue_tick(&q, waiting);
	}
	CHECK(!waiting && t <= 144);

	// the queue comes back right after each skip: each wait is twice the last, up to the longest
	q = (struct q1_frame_queue){0};
	int last = 0;
	for (int i = 0; i < 12; i++) {
		waiting = true;
		q1_frame_queue_came(&q, MS(13.5));
		t = run(&q, &waiting, 9, 10000);
		CHECK(t >= last && t <= (int)Q1_QUEUE_STEADY_MAX + 1);
		CHECK(i == 0 || i > 6 || t > last * 3 / 2);
		last = t;
	}
	CHECK(last > (int)Q1_QUEUE_STEADY_MAX / 2);

	// ten seconds without a queue: short again
	CHECK(run(&q, &waiting, 9, (int)Q1_QUEUE_CALM + 1) == -1);
	waiting = true;
	q1_frame_queue_came(&q, MS(13.5));
	t = run(&q, &waiting, 9, 10000);
	CHECK(t > 0 && t <= 73);

	if (fails == 0) {
		printf("ok\n");
	}
	return fails != 0;
}
