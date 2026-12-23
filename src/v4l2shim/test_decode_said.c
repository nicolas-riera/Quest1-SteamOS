// Unit test of quest1_decode_said.h, with the PC's side as read in its driver. Build: gcc -std=gnu11 -O2 test_decode_said.c
#include "quest1_decode_said.h"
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

enum { T = Q1_SAID_PERIOD_US, N3S = 215, LAG = 7 };
static uint32_t seed = 1;
static int32_t noise(int32_t to) { return seed = seed * 1103515245u + 12345u, (int32_t)((seed >> 16) % (uint32_t)to); }
static int desc(const void *a, const void *b) { return *(const int32_t *)b - *(const int32_t *)a; }

//! driver_vrlink 0x1809f2a70: `took`, what it was told of its last n pictures; `given`, the time it gives a picture from its
//! start to vrlink taking it; `least`, the periods the usual picture waits at least (1 in its table)
static int32_t pc_gives(const int32_t *took, int n, int32_t given, double least)
{
	int32_t v[N3S];
	for (int i = 0; i < n; i++)
		v[i] = given - took[i];
	qsort(v, (size_t)n, sizeof(*v), desc);
	int k = (int)(n * 0.995f);
	const int32_t med = v[n / 2], late = v[k < n - 1 ? k : n - 1];
	int32_t d = 2000 - late;
	if (d + med > 4 * T)
		d = 4 * T - med;
	if (d + med < (int32_t)(least * T))
		d = (int32_t)(least * T) - med;
	given += d > 0 ? d : d < -38 ? -38 : d;
	return given < 5 * T ? given : 5 * T;
}

struct result
{
	double given; // the mean time given, ms, over the last half
	int missed; // of these pictures
	double needed; // what the usual picture took, ms
	int32_t most;
};

//! A minute and a half of stream: steady pictures of 27 to 27 + jitter ms, and, every `every`, a pause of the radio of `pause_us`
static struct result stream(int how, int32_t jitter, int every, int32_t pause_us, double least)
{
	enum { WAS = 0, NOW = 1, ASIS = 2 };
	static struct q1_said s;
	static int32_t told[72 * 90 + N3S], took[72 * 90], gave[72 * 90];
	memset(&s, 0, sizeof(s));
	const int n = 72 * 90;
	int32_t given = 5 * T, late = 0;
	struct result r = {0, 0, 27 + jitter / 2000., 0};
	for (int i = 0; i < n; i++) {
		if (every && i % every == every - 1)
			late = pause_us;
		took[i] = 27000 + noise(jitter) + late;
		late = late > T ? late - T : 0;
		gave[i] = given;
		if (i >= n / 2) {
			r.given += given / 1000. / (n - n / 2);
			r.missed += took[i] > given;
			if (given > r.most)
				r.most = given;
		}
		if (i < LAG)
			continue;
		const int j = i - LAG; // the PC hears of it some pictures later
		told[j] = how == NOW ? q1_said_took(&s, took[j]) : took[j] + (how == WAS ? 5000 : 0);
		if (how == NOW)
			q1_said_waited(&s, gave[j] - took[j]);
		const int k = j + 1 < N3S ? j + 1 : N3S;
		if (k >= 10)
			given = pc_gives(told + j + 1 - k, k, given, least);
	}
	return r;
}

int main(void)
{
	static struct q1_said s;
	// sorted all along, through many more values than it keeps, equal ones and runs of them included
	for (int i = 0; i < 5000; i++) {
		q1_said_took(&s, 20000 + noise(i % 700 < 300 ? 5 : 6000));
		CHECK(s.n == (i + 1 < Q1_SAID_N ? i + 1 : Q1_SAID_N));
		for (int k = 1; k < s.n; k++)
			CHECK(s.sorted[k - 1] <= s.sorted[k]);
	}
	int64_t a = 0, b = 0;
	for (int k = 0; k < s.n; k++)
		a += s.sorted[k], b += s.ring[k];
	CHECK(a == b);

	// 20 s of the long way; then the latest of the last minute, and a little
	memset(&s, 0, sizeof(s));
	for (int i = 0; i < Q1_SAID_FIRST_S * Q1_SAID_SECOND; i++)
		CHECK(q1_said_took(&s, 25000) == 30000);
	CHECK(q1_said_took(&s, 25000) == 25000 - (T - Q1_SAID_SHORTEST_US));
	// a later one: the PC hears at once, twice, of the time it has to give, then of a longer wait, for a minute
	CHECK(q1_said_took(&s, 31000) == 25000 + 6000 + Q1_SAID_SPARE_US - 2000);
	CHECK(q1_said_took(&s, 25000) == 25000 + 6000 + Q1_SAID_SPARE_US - 2000);
	for (int i = 0; i < 59 * Q1_SAID_SECOND; i++)
		CHECK(q1_said_took(&s, 25000) == 25000 - (T - 6000 - Q1_SAID_SPARE_US));
	for (int i = 0; i < 2 * Q1_SAID_SECOND; i++)
		q1_said_took(&s, 25000);
	CHECK(q1_said_took(&s, 25000) == 25000 - (T - Q1_SAID_SHORTEST_US));
	// one that only the long wait catches: the long way, one late alone not told
	CHECK(q1_said_took(&s, 25000 + 17800) == 30000);
	CHECK(q1_said_took(&s, 25000) == 30000);
	// and one that even that misses changes nothing
	for (int i = 0; i < 61 * Q1_SAID_SECOND; i++)
		q1_said_took(&s, 25000);
	CHECK(s.wait == Q1_SAID_SHORTEST_US);
	q1_said_took(&s, 25000 + 40000);
	CHECK(s.wait == Q1_SAID_SHORTEST_US);

	// another session, or the PC's clock set, across the wrap of the 32-bit times too: from the start, as it is
	CHECK(q1_said_took(&s, 25000 + 900000) == 25000 + 900000 + 5000);
	CHECK(q1_said_took(&s, -2000000000) == -2000000000 + 5000);
	CHECK(q1_said_took(&s, 2000000000) == 2000000000 + 5000);

	// a message that is not the one we know, after an update of SteamVR
	CHECK(q1_said_is_end(1000000 - 2000, 1000000) && q1_said_is_end(0xfffff000u, 0x200u));
	CHECK(!q1_said_is_end(0, 1000000) && !q1_said_is_end(1000001, 1000000) && !q1_said_is_end(1, 1000000));
	CHECK(!q1_said_is_end(0x3f800000u, 1000000));

	// the PC. Steady pictures: its rule makes them wait 13.9 ms, 18.9 as the shim was; 4 now, and none is missed
	struct result was = stream(0, 2000, 0, 0, 1), asis = stream(2, 2000, 0, 0, 1), now = stream(1, 2000, 0, 0, 1);
	printf("steady: given %.1f, %.1f as it is, now %.1f ms; missed %d, now %d\n", was.given, asis.given, now.given,
	       was.missed, now.missed);
	CHECK(was.given - was.needed > 18.5 && was.given - was.needed < 19.5);
	CHECK(asis.given - asis.needed > 13.5 && asis.given - asis.needed < 14.5);
	CHECK(now.given < was.given - 13);
	CHECK(!was.missed && !now.missed);
	// one 8 ms late every 10 s: caught, and still sooner than it was
	was = stream(0, 2000, 720, 8000, 1), now = stream(1, 2000, 720, 8000, 1);
	printf("8 ms late now and then: given %.1f, now %.1f ms; missed %d, now %d\n", was.given, now.given, was.missed, now.missed);
	CHECK(now.given < was.given - 7);
	CHECK(!was.missed && !now.missed);
	// 17 ms late: it takes the wait it had, and no more pictures miss than did
	was = stream(0, 2000, 720, 16000, 1), now = stream(1, 2000, 720, 16000, 1);
	printf("16 ms late now and then: given %.1f, now %.1f ms; missed %d, now %d\n", was.given, now.given, was.missed, now.missed);
	CHECK(now.given < was.given + 1 && now.missed <= was.missed);
	// uneven all along: never later than it was, none missed
	was = stream(0, 14000, 0, 0, 1), now = stream(1, 14000, 0, 0, 1);
	printf("uneven: given %.1f, now %.1f ms; missed %d, now %d\n", was.given, now.given, was.missed, now.missed);
	CHECK(now.given <= was.given && now.missed <= was.missed);
	// a PC whose usual picture waits half a period only: the long way, and none is missed
	now = stream(1, 2000, 0, 0, 0.5);
	printf("a PC with half a period: now %.1f ms, missed %d\n", now.given, now.missed);
	CHECK(!now.missed);
	printf(failed ? "%d failed\n" : "ok\n", failed);
	return failed != 0;
}
