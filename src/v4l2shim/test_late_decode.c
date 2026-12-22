// Unit test of quest1_late_decode.h, with a model of the PC's side. Build: gcc -std=gnu11 -O2 test_late_decode.c
#include "quest1_late_decode.h"
#include <stdio.h>
#include <stdlib.h>

static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			failed++; \
			printf("FAILED line %d: %s\n", __LINE__, #c); \
		} \
	} while (0)

static uint32_t seed;
static int32_t noise(int32_t to) { return seed = seed * 1103515245u + 12345u, (int32_t)((seed >> 16) % (uint32_t)to); }

//! What the PC allows for a picture (it adds a lateness at once, takes 2.7 ms a second back), its mean over the second half of a
//! minute, and the pictures that missed it. `every`: pictures between two pauses of the radio that make `late` pictures late
static double pc(bool held, int every, int32_t pause_us, int *missed)
{
	static struct q1_late s;
	memset(&s, 0, sizeof(s));
	double allow = 30000, sum = 0;
	int n = 72 * 60, late = 0;
	*missed = 0;
	for (int i = 0; i < n; i++) {
		if (every && i % every == every - 1)
			late = pause_us;
		int32_t took = 25000 + noise(3000) + late;
		late = late > 14000 ? late - 14000 : 0; // the next picture was held up a period less
		int32_t said = held ? q1_late_said(&s, took) : took;
		CHECK(said <= took);
		if (i >= n / 2) {
			sum += allow;
			*missed += took > allow + 5000; // the margin of quest1_decode_margin.h
		}
		allow = said > allow ? said : allow - 2700. / 72 > said ? allow - 2700. / 72 : said;
	}
	return sum / (n - n / 2);
}

int main(void)
{
	static struct q1_late s;
	// sorted all along, through many more values than it keeps, equal ones and runs of them included
	for (int i = 0; i < 5000; i++) {
		q1_late_said(&s, 20000 + noise(i % 700 < 300 ? 5 : 9000));
		CHECK(s.n == (i + 1 < Q1_LATE_N ? i + 1 : Q1_LATE_N));
		for (int k = 1; k < s.n; k++)
			CHECK(s.sorted[k - 1] <= s.sorted[k]);
	}
	int64_t a = 0, b = 0;
	for (int k = 0; k < s.n; k++)
		a += s.sorted[k], b += s.ring[k];
	CHECK(a == b);

	// nothing held back until there is enough to tell
	memset(&s, 0, sizeof(s));
	for (int i = 0; i < Q1_LATE_MIN; i++)
		CHECK(q1_late_said(&s, 25000 + i) == 25000 + i);
	CHECK(q1_late_said(&s, 60000) < 26000); // now one alone is
	CHECK(q1_late_said(&s, 24000) == 24000); // and an early one never

	// a lasting change is said as it is within 8 pictures
	for (int i = 0; i < 2 * Q1_LATE_N; i++)
		q1_late_said(&s, 25000);
	int k = 0;
	while (k < 100 && q1_late_said(&s, 40000) != 40000)
		k++;
	CHECK(k > 2 && k < 8);

	// another session, or the PC's clock set: at once, and across the wrap of the 32-bit times
	CHECK(q1_late_said(&s, 25000 + 900000) == 25000 + 900000);
	CHECK(q1_late_said(&s, -2000000000) == -2000000000);
	CHECK(q1_late_said(&s, 2000000000) == 2000000000);

	// the PC: a pause every 4 s no longer makes every picture later, and steady pictures are where they were
	int m0, m1;
	double w0 = pc(false, 288, 30000, &m0), w1 = pc(true, 288, 30000, &m1);
	CHECK(w0 > w1 + 5000);
	CHECK(w1 < 29000);
	CHECK(m1 <= m0 + 16); // of 2160 pictures
	w0 = pc(false, 0, 0, &m0), w1 = pc(true, 0, 0, &m1);
	CHECK(w0 - w1 < 300 && w1 <= w0);
	CHECK(m0 == 0 && m1 == 0);
	printf(failed ? "%d failed\n" : "ok\n", failed);
	return failed != 0;
}
