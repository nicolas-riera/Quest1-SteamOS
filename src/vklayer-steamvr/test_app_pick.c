// test_app_pick.c: when a game's picture may be handed over, by vrcompositor's picks (quest1_app_pick.h). On the PC: tests/test_native.py
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quest1_app_pick.h"

static int failed;
#define CHECK(x) ((x) ? (void)0 : (void)(printf("line %d: %s\n", __LINE__, #x), failed = 1))
#define MS 1000000ll

int main(void)
{
	// the period from the picks: known at the second, not moved by a late or a missing one, new after eight that agree
	struct q1_pick_clock c = {0};
	const int64_t per = 13920000;
	int64_t t = 5000 * MS;
	CHECK(q1_pick_period(&c, t) == 0);
	for (int i = 0; i < 200; i++)
		q1_pick_period(&c, t += per + (i % 3 - 1) * 200000);
	CHECK(llabs(c.period_ns - per) < 60000);
	q1_pick_period(&c, t += 2 * per);
	q1_pick_period(&c, t += per + 5 * MS);
	q1_pick_period(&c, t += per - 5 * MS);
	CHECK(llabs(c.period_ns - per) < 60000);
	for (int i = 0; i < 12; i++)
		q1_pick_period(&c, t += 9640000);
	CHECK(llabs(c.period_ns - 9640000) < 10000);
	CHECK(q1_pick_period(&c, t += 3000 * MS) == 0); // no picture for so long: another game, or another rate

	// the page: nothing before it is written, when it is old, odd, or of a time that is not
	char path[] = "/tmp/q1pickXXXXXX";
	close(mkstemp(path));
	struct q1_app_pick *w = q1_pick_map(path, true), got;
	const struct q1_app_pick *r = q1_pick_map(path, false);
	CHECK(w && r && !q1_pick_read(r, t, &got) && !q1_pick_read(NULL, t, &got) && !q1_pick_map("/nowhere/at-all", false));
	q1_pick_say(w, t, per, 30 * MS);
	CHECK(q1_pick_read(r, t + 5 * MS, &got) && got.pick_ns == t && got.period_ns == per && got.shown_ns == 30 * MS);
	CHECK(!q1_pick_read(r, t + 101 * MS, &got) && !q1_pick_read(r, t - 20 * MS, &got));
	q1_pick_say(w, t, 0, 0);
	CHECK(!q1_pick_read(r, t + MS, &got));
	q1_pick_say(w, t, per, 0);
	w->seq |= 1; // a vrcompositor that died as it wrote
	CHECK(!q1_pick_read(r, t + MS, &got));
	q1_pick_say(w, t, per, 30 * MS);
	CHECK(q1_pick_read(r, t + MS, &got));

	// the window: from 1.5 ms after a pick to half a period after it, whatever the pick that is known is
	const struct q1_app_pick p = {Q1_PICK_MAGIC, 0, t, per, 30 * MS};
	for (int64_t a = -per + 1; a < 5 * per; a += 37000) {
		const int64_t h = q1_pick_hold(&p, t + a), at = ((a + h) % per + per) % per;
		CHECK(h >= 0 && h < per && at >= Q1_PICK_AFTER_NS && at <= per / 2);
		CHECK(q1_pick_hold(&p, t + a + h) == 0); // once is enough
		// shown at the next pick after it was handed over, never at one that is gone
		const int64_t shown = q1_pick_display(&p, t + a + h) - 30 * MS - (t + a + h);
		CHECK(shown >= per / 2 && shown < per);
	}
	CHECK(q1_pick_hold(&p, t + 5 * MS) == 0 && q1_pick_hold(&p, t) == Q1_PICK_AFTER_NS && q1_pick_hold(&p, t - 2 * MS) == 2 * MS + Q1_PICK_AFTER_NS);

	// SteamVR's moment as it was traced at 72 Hz, 2 ms before the pick and moving by less: with the GPU done 1 to 6 ms later, no pick without
	// a new picture, and none passed over. Without the window every seventh is.
	for (int held = 0; held < 2; held++) {
		int again = 0, passed = 0;
		int64_t last = -1;
		int64_t done[400];
		srand(3);
		for (int k = 0; k < 400; k++) {
			int64_t hand = t + k * per - 2 * MS + (rand() % 1600 - 800) * 1000;
			hand += held ? q1_pick_hold(&p, hand) : 0;
			done[k] = hand + (1000 + rand() % 5000) * 1000ll;
		}
		for (int k = 2; k < 398; k++) {
			int64_t n = -1;
			for (int i = 0; i < 400; i++)
				n = done[i] <= t + k * per ? i : n;
			again += last >= 0 && n == last;
			passed += last >= 0 && n > last + 1;
			last = n;
		}
		CHECK(held ? !again && !passed : again > 20 && passed > 20);
	}
	unlink(path);
	if (!failed)
		printf("ok\n");
	return failed;
}
