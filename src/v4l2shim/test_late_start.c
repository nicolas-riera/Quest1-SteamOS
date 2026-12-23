// Unit test of quest1_late_start.h, with vrcompositor's side: it copies a fixed time after vrlink's frame starts.
// Build: gcc -std=gnu11 -O2 test_late_start.c -o test_late_start
#include "quest1_late_start.h"
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			failed++; \
			printf("FAILED line %d: %s\n", __LINE__, #c); \
		} \
	} while (0)

static uint32_t seed = 3;
static int32_t noise(int32_t to) { return seed = seed * 1103515245u + 12345u, (int32_t)((seed >> 16) % (uint32_t)to); }

//! `n` pictures copied `at` us (and up to 600 more) after vrlink's frame starts; every `every`, vrcompositor is `early` us sooner.
//! Returns the shortest time between a submit and its copy over the last half, those early ones aside
static int32_t run(struct q1_start *s, int n, int32_t at, int every, int32_t early)
{
	int32_t least = 1 << 30;
	for (int i = 0; i < n; i++) {
		const bool odd = every && i % every == every - 1;
		const int32_t age = at + noise(600) - s->wait_us - (odd ? early : 0);
		if (i > n / 2 && !odd && age < least)
			least = age;
		const int32_t was = s->wait_us, now = q1_start_copied(s, age > 0 ? (uint32_t)age : 0);
		CHECK(now - was <= Q1_START_STEP_US && was - now <= Q1_START_STEP_US);
		CHECK(now >= 0 && now <= Q1_START_MOST_US);
	}
	return least;
}

int main(void)
{
	static struct q1_start s;
	// nothing heard: no wait, and none for the first 4 s
	CHECK(s.wait_us == 0);
	for (int i = 0; i < Q1_START_N - 1; i++)
		CHECK(q1_start_copied(&s, 14800) == 0);
	// as measured, copied 14.8 ms after: about 9 ms later within 10 s, and the reserve is kept
	int32_t least = run(&s, 72 * 30, 14500, 0, 0);
	printf("wait %.2f ms, copied %.2f ms after the submit at the least\n", s.wait_us / 1000., least / 1000.);
	CHECK(s.wait_us > 8700 && s.wait_us < 9300);
	CHECK(least > Q1_START_KEEP_US - 400);
	// one copy 4 ms early every 30 s: nothing moves
	const int32_t was = s.wait_us;
	run(&s, 72 * 90, 14500, 72 * 30, 4000);
	CHECK(s.wait_us > was - 200 && s.wait_us < was + 200);
	// vrcompositor copies 4 ms sooner from now on: the wait gives them back within 3 s
	least = run(&s, 72 * 6, 10500, 0, 0);
	CHECK(s.wait_us < 5400);
	CHECK(run(&s, 72 * 30, 10500, 0, 0) > Q1_START_KEEP_US - 400);
	// one that copies right after the submit: no wait at all
	run(&s, 72 * 30, 3000, 0, 0);
	CHECK(s.wait_us == 0);
	// and never more than the most, whatever is said
	run(&s, 72 * 60, 40000, 0, 0);
	CHECK(s.wait_us == Q1_START_MOST_US);
	printf(failed ? "%d failed\n" : "ok\n", failed);
	return failed != 0;
}
