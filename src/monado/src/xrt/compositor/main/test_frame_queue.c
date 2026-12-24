// Unit test of quest1_frame_queue.h: Monado's ticks over a model of vrcompositor's frames, some of which come after the tick they
// were made for. Rare ones must not leave the frames after them late; when they are the rule, every frame is shown once.
// Build: gcc -std=gnu11 -O2 test_frame_queue.c -o test_frame_queue
#include "quest1_frame_queue.h"

#include <stdio.h>

static int fails;
#define CHECK(c, ...)                                                                                                  \
	do {                                                                                                               \
		if (!(c)) {                                                                                                    \
			fprintf(stderr, "%s:%d: %s: ", __FILE__, __LINE__, #c);                                                    \
			fprintf(stderr, __VA_ARGS__);                                                                              \
			fputc('\n', stderr);                                                                                       \
			fails++;                                                                                                   \
		}                                                                                                              \
	} while (0)

//! The same numbers on every system (rand() is not)
static uint32_t seed = 1;
static uint32_t
rnd(uint32_t n)
{
	seed = seed * 1664525u + 1013904223u;
	return (uint32_t)(((uint64_t)seed * n) >> 32);
}

struct shown
{
	double late;  //!< frames shown a period after their tick, of 100
	double steps; //!< irregular steps a second: a frame shown again, or one left out
};

//! n ticks; one frame in `every` comes after its tick (0: none), and with it up to `burst` more
static struct shown
run(struct q1_frame_queue *q, int n, uint32_t every, uint32_t burst)
{
	int have[2], count = 0, last = -1, late = 0, steps = 0;
	uint32_t left = 0;
	bool before = false; // the last frame was late
	for (int k = 0; k < n; k++) {
		if (left == 0 && every && rnd(every) == 0) {
			left = 1 + (burst ? rnd(burst + 1) : 0);
		}
		const bool is_late = left > 0;
		left -= is_late;
		for (int f = before ? k - 1 : k; f <= (is_late ? k - 1 : k); f++) { // what comes before tick k
			if (count == 2) {
				have[0] = have[1]; // three in one period: the oldest is skipped
				count = 1;
			}
			have[count++] = f;
			q1_frame_queue_came(q);
		}
		before = is_late;
		if (q1_frame_queue_tick(q, count == 2)) {
			have[0] = have[1];
			count = 1;
		}
		int now = last;
		if (count) {
			now = have[0];
			have[0] = have[1];
			count--;
		}
		steps += k > 0 && now != last + 1;
		late += now < k;
		last = now;
	}
	return (struct shown){100.0 * late / n, steps * 72.0 / n};
}

int
main(void)
{
	struct q1_frame_queue q = {0};
	const int n = 72 * 120;

	// all of them in time
	struct shown s = run(&q, n, 0, 0);
	CHECK(s.late == 0 && s.steps == 0, "%.1f %% late, %.1f steps", s.late, s.steps);

	// one late frame leaves nothing behind it
	CHECK(!q1_frame_queue_tick(&q, false), "nothing waits");
	q1_frame_queue_came(&q);
	q1_frame_queue_came(&q);
	CHECK(q1_frame_queue_tick(&q, true), "the older one stays");

	// one in 280 (at rest), in 70, in 29 (worn, in a game): only those are late
	const uint32_t every[] = {280, 70, 29};
	for (int i = 0; i < 3; i++) {
		q = (struct q1_frame_queue){0};
		s = run(&q, n, every[i], 0);
		CHECK(s.late < 250.0 / every[i], "one in %u: %.1f %% late", every[i], s.late);
	}
	// a few in a row now and then
	q = (struct q1_frame_queue){0};
	s = run(&q, n, 140, 3);
	CHECK(s.late < 8, "bursts: %.1f %% late", s.late);

	// every other one, one in four: the queue makes the motion regular
	q = (struct q1_frame_queue){0};
	(void)run(&q, 144, 2, 0);
	s = run(&q, n, 2, 0);
	CHECK(s.steps < 0.2, "every other one: %.1f steps", s.steps);
	s = run(&q, n, 4, 0);
	CHECK(s.steps < 1, "one in four: %.1f steps", s.steps);

	// one in ten, in 14, in 17, for ten minutes: either way, but not back and forth
	const uint32_t many[] = {10, 14, 17};
	for (int i = 0; i < 3; i++) {
		q = (struct q1_frame_queue){0};
		int changes = 0;
		for (int k = 0; k < n * 5; k++) {
			const bool was = q.stays;
			(void)run(&q, 1, many[i], 0);
			changes += was != q.stays;
		}
		CHECK(changes <= 20, "one in %u: %d changes", many[i], changes);
		q = (struct q1_frame_queue){0};
		(void)run(&q, 1440, many[i], 0);
		s = run(&q, n, many[i], 0);
		CHECK(many[i] == 17 || s.steps < 1, "one in %u: %.1f steps", many[i], s.steps);
	}

	// and it goes within eight seconds once they come in time again
	q = (struct q1_frame_queue){0};
	(void)run(&q, n, 4, 0);
	(void)run(&q, 860, 0, 0);
	s = run(&q, n, 0, 0);
	CHECK(s.late == 0, "in time again: %.1f %% late", s.late);

	if (fails == 0) {
		printf("ok\n");
	}
	return fails != 0;
}
