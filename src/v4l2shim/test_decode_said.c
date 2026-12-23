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

	// as it is until there is enough to tell; then earlier by what the PC's period has too much
	memset(&s, 0, sizeof(s));
	for (int i = 0; i < Q1_SAID_MIN; i++)
		CHECK(q1_said_took(&s, 25000) == 25000);
	CHECK(q1_said_took(&s, 25000) == 25000 - (T - Q1_SAID_SPARE_US));
	CHECK(q1_said_took(&s, 60000) == 25000 - (T - Q1_SAID_SPARE_US)); // one late alone is not told
	// a lasting change is said within 8 pictures
	for (int i = 0; i < 2 * Q1_SAID_N; i++)
		q1_said_took(&s, 25000);
	int k = 0;
	while (k < 100 && q1_said_took(&s, 33000) < 33000 - (T - Q1_SAID_SPARE_US))
		k++;
	CHECK(k > 2 && k < 8);

	// a pause of 300 ms (2026-12-23, worn: told as it was, the PC gave its most for 9 s): not told
	for (int i = 0; i < 2 * Q1_SAID_N; i++)
		q1_said_took(&s, 25000);
	for (int i = 0; i < 20; i++)
		CHECK(q1_said_took(&s, 325000 - i * T) < 25000);
	// the PC's clock changed, or another session: within half a second, across the wrap of the 32-bit times too
	int32_t to[] = {25000 + 900000, -2000000000, 2000000000};
	for (int c = 0; c < 3; c++) {
		for (int i = 0; i < Q1_SAID_FAR_N; i++)
			q1_said_took(&s, to[c]);
		CHECK(q1_said_took(&s, to[c]) == to[c]);
		for (int i = 0; i < Q1_SAID_N; i++)
			q1_said_took(&s, to[c]);
	}

	// a message that is not the one we know, after an update of SteamVR
	CHECK(q1_said_is_end(1000000 - 2000, 1000000) && q1_said_is_end(0xfffff000u, 0x200u));
	CHECK(!q1_said_is_end(0, 1000000) && !q1_said_is_end(1000001, 1000000) && !q1_said_is_end(1, 1000000));
	CHECK(!q1_said_is_end(0x3f800000u, 1000000));

	// the PC. Steady pictures: its rule makes them wait 13.9 ms, 18.9 as the shim was; 7 now, and none is missed
	struct result was = stream(0, 2000, 0, 0, 1), asis = stream(2, 2000, 0, 0, 1), now = stream(1, 2000, 0, 0, 1);
	printf("steady: given %.1f, %.1f as it is, now %.1f ms; missed %d, now %d\n", was.given, asis.given, now.given,
	       was.missed, now.missed);
	CHECK(was.given - was.needed > 18.5 && was.given - was.needed < 19.5);
	CHECK(asis.given - asis.needed > 13.5 && asis.given - asis.needed < 14.5);
	CHECK(now.given < was.given - 10);
	CHECK(!was.missed && !now.missed);
	// a pause of 30 ms every 4 s, of 300 ms every 20: sooner still, and only the late pictures miss
	was = stream(0, 3000, 288, 30000, 1), now = stream(1, 3000, 288, 30000, 1);
	printf("pauses of 30 ms: given %.1f, now %.1f ms; missed %d, now %d\n", was.given, now.given, was.missed, now.missed);
	CHECK(now.given < was.given - 10);
	CHECK(now.missed <= was.missed + 2 * 72 * 45 / 288);
	now = stream(1, 3000, 1440, 300000, 1);
	printf("pauses of 300 ms: now %.1f ms, %.1f at most\n", now.given, now.most / 1000.);
	CHECK(now.most < now.given * 1000 + 6000);
	// uneven pictures: never more time than before
	was = stream(0, 14000, 0, 0, 1), now = stream(1, 14000, 0, 0, 1);
	printf("uneven: given %.1f, now %.1f ms; missed %d, now %d\n", was.given, now.given, was.missed, now.missed);
	CHECK(now.given <= was.given && now.missed <= was.missed + 1);
	// a PC that lets the usual picture wait half a period only, or as little as the late ones allow: still not missed
	for (double least = 0.5; least >= 0; least -= 0.5) {
		now = stream(1, 2000, 0, 0, least);
		printf("a PC with %.1f period: now %.1f ms, missed %d\n", least, now.given, now.missed);
		CHECK(now.missed <= 2 && now.given - now.needed < 10);
	}
	printf(failed ? "%d failed\n" : "ok\n", failed);
	return failed != 0;
}
