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

enum { T = 13924, // the panels' period, which vrlink gives the PC
        N3S = 215, LAG = 7 };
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
	enum { PLAIN = 0, NOW = 1, ASIS = 2 }; // the 5 ms alone; the shim; what vrlink says
	static struct q1_said s;
	static int32_t told[72 * 90 + N3S], took[72 * 90];
	memset(&s, 0, sizeof(s));
	const int n = 72 * 90;
	int32_t given = 5 * T, late = 0;
	struct result r = {0, 0, 27 + jitter / 2000., 0};
	for (int i = 0; i < n; i++) {
		if (every && i % every == every - 1)
			late = pause_us;
		took[i] = 27000 + noise(jitter) + late;
		late = late > T ? late - T : 0;
		if (i >= n / 2) {
			r.given += given / 1000. / (n - n / 2);
			r.missed += took[i] > given;
			if (given > r.most)
				r.most = given;
		}
		if (i < LAG)
			continue;
		const int j = i - LAG; // the PC hears of it some pictures later
		told[j] = how == NOW ? q1_said_took(&s, took[j]) : took[j] + (how == PLAIN ? 5000 : 0);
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

	// nothing held back until there is enough to tell
	memset(&s, 0, sizeof(s));
	for (int i = 0; i < Q1_SAID_MIN; i++)
		CHECK(q1_said_took(&s, 25000 + i) == 30000 + i);
	CHECK(q1_said_took(&s, 60000) < 31000);  // now one alone is
	CHECK(q1_said_took(&s, 24000) == 29000); // and an early one never
	// a lasting change is said as it is within 8 pictures
	for (int i = 0; i < 2 * Q1_SAID_N; i++)
		q1_said_took(&s, 25000);
	int k = 0;
	while (k < 100 && q1_said_took(&s, 40000) != 45000)
		k++;
	CHECK(k > 2 && k < 8);
	// another session, or the PC's clock set: at once, and across the wrap of the 32-bit times
	CHECK(q1_said_took(&s, 25000 + 900000) == 25000 + 900000 + 5000);
	CHECK(q1_said_took(&s, -2000000000) == -2000000000 + 5000);
	CHECK(q1_said_took(&s, 2000000000) == 2000000000 + 5000);

	// a message that is not the one we know, after an update of SteamVR
	CHECK(q1_said_is_end(1000000 - 2000, 1000000) && q1_said_is_end(0xfffff000u, 0x200u));
	CHECK(!q1_said_is_end(0, 1000000) && !q1_said_is_end(1000001, 1000000) && !q1_said_is_end(1, 1000000));
	CHECK(!q1_said_is_end(0x3f800000u, 1000000));

	// the PC. Steady pictures: its rule makes them wait 13.9 ms, 18.9 with ours, and none is missed
	struct result asis = stream(2, 2000, 0, 0, 1), now = stream(1, 2000, 0, 0, 1);
	printf("steady: given %.1f as vrlink says it, %.1f with the shim\n", asis.given, now.given);
	CHECK(asis.given - asis.needed > 13.5 && asis.given - asis.needed < 14.5);
	CHECK(now.given - now.needed > 18.5 && now.given - now.needed < 19.5);
	CHECK(!now.missed);
	// a pause of 30 ms every 4 s: it makes the pictures after it no later
	struct result plain = stream(0, 3000, 288, 30000, 1);
	now = stream(1, 3000, 288, 30000, 1);
	printf("pauses: given %.1f with the 5 ms alone, %.1f with the shim; missed %d and %d\n", plain.given, now.given, plain.missed, now.missed);
	CHECK(now.given < plain.given - 1.5);
	CHECK(now.missed <= plain.missed + 2 * 72 * 45 / 288);
	// uneven pictures, up to 14 ms apart: none is missed
	now = stream(1, 14000, 0, 0, 1);
	CHECK(!now.missed);
	printf(failed ? "%d failed\n" : "ok\n", failed);
	return failed != 0;
}
