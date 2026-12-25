// test_rate_lock.c: a Quest game at 72 while the panels run at another rate (quest1_rate_lock.h). On the PC: tests/test_native.py
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quest1_rate_lock.h"
#include "../monado/src/xrt/compositor/main/quest1_direct_proto.h"

#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("%s:%d: %s\n", __FILE__, __LINE__, #c); \
			exit(1); \
		} \
	} while (0)
#define S 1000000000ll

int main(void)
{
	char path[] = "/tmp/q1lockXXXXXX";
	close(mkstemp(path));
	struct q1_rate_lock *l = q1_lock_map(path), *d = q1_lock_map(path); // the layer's and the driver's
	CHECK(l && d && l != d);
	int64_t v, p, now = 100 * S;
	uint64_t c;

	// nothing said yet, or no page at all: SteamVR as it was
	CHECK(q1_lock_panel(l, now) == 0 && q1_lock_panel(NULL, now) == 0);
	CHECK(!q1_lock_clock(d, now, &v, &p, &c) && !q1_lock_clock(NULL, now, &v, &p, &c));
	// SteamVR below the panels' rate without a game: a change of rate under way, the vblanks stay the panels'
	CHECK(q1_lock_period(0, 72, 104, q1d_real_period_ns(104)) == 0);

	q1_lock_say(d, 104, now);
	CHECK(q1_lock_panel(l, now + S) == 104);
	// the driver is gone: its word with it
	CHECK(q1_lock_panel(l, now + 3 * S) == 0);
	q1_lock_say(d, 0, now);
	CHECK(q1_lock_panel(l, now) == 0);

	// 72 at each of the panels' rates, and in step with them for good: after 72 vblanks the panels had `hz` of theirs
	const uint32_t rates[] = {80, 90, 104};
	for (int i = 0; i < 3; i++) {
		const int64_t per = q1d_real_period_ns(rates[i]), lock = q1_lock_period(rates[i], 72, rates[i], per);
		CHECK(llabs(lock - q1d_real_period_ns(72)) < 100);
		CHECK(llabs(lock * 72 - per * rates[i]) < 100);
	}
	// the panels at the game's rate, below it, or not yet at the one asked for: theirs
	CHECK(q1_lock_period(72, 72, 72, q1d_real_period_ns(72)) == 0);
	CHECK(q1_lock_period(60, 72, 60, q1d_real_period_ns(60)) == 0);
	CHECK(q1_lock_period(104, 72, 72, q1d_real_period_ns(72)) == 0);
	// vrcompositor has not taken the game's rate yet, or has not said one
	CHECK(q1_lock_period(104, 104, 104, q1d_real_period_ns(104)) == 0);
	CHECK(q1_lock_period(104, 0, 104, q1d_real_period_ns(104)) == 0);

	// the clock, from one to the other
	q1_lock_tick(l, now, 13924000);
	q1_lock_tick(l, now + 13924000, 13924000);
	CHECK(q1_lock_clock(d, now + 20000000, &v, &p, &c) && v == now + 13924000 && p == 13924000 && c == 2);
	CHECK(!q1_lock_clock(d, now + S, &v, &p, &c)); // it stopped
	q1_lock_tick(l, now + 2 * 13924000, 0);
	CHECK(!q1_lock_clock(d, now + 30000000, &v, &p, &c)); // the panels' again
	const uint32_t seq = l->seq;
	q1_lock_tick(l, now + 3 * 13924000, 0);
	CHECK(l->seq == seq); // said once
	// a writer that died in the middle of it does not hold the driver
	l->seq = 7;
	CHECK(!q1_lock_clock(d, now, &v, &p, &c));
	// nor the next one's clock
	q1_lock_tick(l, now, 13924000);
	CHECK(q1_lock_clock(d, now, &v, &p, &c) && v == now);

	// the game is over and SteamVR still at its 72 for 15 s: the panels are kept at theirs, and vrcompositor's vblanks with its 72, until it goes back
	int64_t ran = 0;
	CHECK(!q1_lock_holds(false, now, &ran)); // no game since the start
	CHECK(q1_lock_holds(true, now, &ran) && q1_lock_holds(false, now + 15 * S, &ran));
	CHECK(q1_lock_period(104, 72, 104, q1d_real_period_ns(104)) != 0 && q1_lock_period(104, 104, 104, q1d_real_period_ns(104)) == 0);
	CHECK(!q1_lock_holds(false, now + 41 * S, &ran)); // a word that would outlive its reason
	CHECK(q1_lock_holds(true, now + 50 * S, &ran) && q1_lock_holds(false, now + 60 * S, &ran)); // the next game

	CHECK(q1_lock_game_hz(104, 0) == 72 && q1_lock_game_hz(72, 0) == 72 && q1_lock_game_hz(60, 0) == 60);
	CHECK(q1_lock_game_hz(60, 71.82f) == 60 && q1_lock_game_hz(90, 59.85f) == 72); // the panels' rate was changed since
	CHECK(q1_lock_game_hz(104, 89.77f) == 0); // chosen for this game by somebody
	unlink(path);
	printf("ok\n");
	return 0;
}
