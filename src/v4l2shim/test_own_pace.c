// test_own_pace.c: vrlink's frames at the panels' pace (quest1_own_pace.h): one a tick, whatever comes in between.
// Build: gcc -std=gnu11 -O2 -Wall test_own_pace.c -o test_own_pace
#include "quest1_own_pace.h"

#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c) && fails++ < 10) \
			printf("%s:%d: %s\n", __FILE__, __LINE__, #c); \
	} while (0)

int main(void)
{
	const int64_t per[3] = {9640000, 11139000, 13924000}, ms = 1000000;
	srand(2);
	for (int r = 0; r < 3; r++) {
		int64_t now = 5000 * ms, last = 0, lead = 6 * ms, vs0 = 4000 * ms + 12345;
		unsigned frames = 0;
		const int64_t from = now;
		for (int i = 0; i < 20000; i++) {
			// (the page's vsync: the last one, or the one before when Monado's thread is late)
			const int64_t vs = vs0 + ((now - vs0) / per[r] - rand() % 2) * per[r];
			const int64_t t = q1_pace_next(now, last, vs, per[r], lead);
			CHECK(((t - (vs0 - lead)) % per[r] + per[r]) % per[r] == 0); // a tick
			CHECK(t > last && t - now <= per[r] + per[r] / 2 && now - t <= per[r]);
			if (last)
				CHECK(t - last >= per[r]);
			now = (t > now ? t : now) + 50000 + rand() % (int)(per[r] * 9 / 10); // vrlink's own work, less than a period
			last = t;
			frames++;
		}
		const double rate = frames / ((double)(now - from) / 1e9), want = 1e9 / (double)per[r];
		CHECK(rate > want * 0.999 && rate < want * 1.001);
		// a long pause: the next frame is of a tick just past, not of an old one
		now += 1000 * ms;
		const int64_t t = q1_pace_next(now, last, vs0, per[r], lead);
		CHECK(t <= now && now - t < per[r]);
	}
	// when it will be seen: the vsync of the tick that takes it and SteamVR's own way to the light, however far vrcompositor is behind
	for (int i = 0; i < 1000; i++) {
		const int64_t p = 9640000, light = 3200000, mono = 7000 * ms, raw = mono - 130 * ms, vs = mono - rand() % (int)p, tick = vs + p - 9310000 + p;
		const int64_t was = raw - rand() % (int)(2 * p);
		struct q1_seen s = {raw, was, p, was + (2 + rand() % 3) * p + light};
		CHECK(q1_seen_own(&s, mono, tick, vs - 3 * p, p, 9310000));
		CHECK(s.now == raw && s.seen - raw == tick + 9310000 - mono + light && s.seen > raw);
		CHECK(raw - s.vsync == mono - vs && s.period == p);
	}
	struct q1_seen odd = {1, 2, 3, 4}, same = odd;
	CHECK(!q1_seen_own(&odd, 1000, 2000, 0, 9640000, 9310000) && odd.now == same.now && odd.seen == same.seen);
	// the picture's place in the frame: as late as the copy lets it, after the warp began
	struct q1_keep k = {.n = 0};
	int32_t keep = 0;
	for (int i = 0; i < 3000; i++)
		keep = q1_keep_made(&k, i % 97 == 0 ? 20000 : 3400 + rand() % 300, 9640); // (a slow one a second: not waited for)
	CHECK(keep > 2800 && keep < 3200);
	int slower = 0;
	for (int i = 0; i < 60; i++) { // longer copies all at once, and the pictures sooner within a third of a second
		keep = q1_keep_made(&k, 6500, 9640);
		slower += keep >= 5800;
	}
	CHECK(slower > 30 && keep >= 5900 && keep <= 9640 - Q1_PACE_AFTER_US);
	for (int i = 0; i < 40; i++)
		keep = q1_keep_made(&k, 12000, 9640);
	CHECK(keep == 9640 - Q1_PACE_AFTER_US); // (never before the warp)
	for (int i = 0; i < 2000; i++)
		keep = q1_keep_made(&k, 900, 9640);
	CHECK(keep == Q1_PACE_LEAST_US);
	if (!fails)
		printf("test_own_pace: all checks passed\n");
	return fails != 0;
}
