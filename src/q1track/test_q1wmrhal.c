/* test_q1wmrhal.c: q1wmrhal.h, when the CONTROLLER frames are exposed for the WMR controllers. Exits 0 when every check
 * passes. gcc -std=gnu11 -o /tmp/t test_q1wmrhal.c && /tmp/t */
#include <stdio.h>
#include <string.h>

#include "q1wmrhal.h"

static int fails;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
			fails++; \
		} \
	} while (0)

int main(void)
{
	static struct q1wmr_shm s;
	const int64_t now = 50000000000ll;
	CHECK(!q1wmr_hal_awake(NULL, now)); /* no q1wmrd */
	CHECK(!q1wmr_hal_awake(&s, now));   /* no controller */
	for (int h = 0; h < 2; h++) {
		memset(&s, 0, sizeof(s));
		s.hand[h].connected = 1;
		s.hand[h].time_ns = now - 5000000;
		CHECK(q1wmr_hal_awake(&s, now));
		s.hand[h].asleep = 1; /* put down: the Touch controllers' exposure */
		CHECK(!q1wmr_hal_awake(&s, now));
		s.hand[h].asleep = 0, s.hand[h].time_ns = now - Q1WMR_HAL_STALE_NS; /* q1wmrd died */
		CHECK(!q1wmr_hal_awake(&s, now));
		s.hand[h].time_ns = now, s.hand[h].connected = 0; /* switched off */
		CHECK(!q1wmr_hal_awake(&s, now));
	}
	for (int h = 0; h < 2; h++) { /* the Touch controller of a WMR one's hand sleeps only while the driver says so */
		memset(&s, 0, sizeof(s));
		s.hand[h].connected = 1, s.hand[h].time_ns = now;
		CHECK(!q1wmr_hal_touch_off(&s, h, now) && !q1wmr_hal_touch_off(NULL, h, now));
		s.hand[h].touch_off = 1;
		CHECK(q1wmr_hal_touch_off(&s, h, now) && !q1wmr_hal_touch_off(&s, !h, now));
		CHECK(!q1wmr_hal_touch_off(&s, h, now + Q1WMR_HAL_STALE_NS)); /* q1wmrd died */
		s.hand[h].connected = 0;
		CHECK(!q1wmr_hal_touch_off(&s, h, now));
	}
	/* never darker than Meta's own, the other fields kept */
	struct sb_exposure e = {{{40, 48, 7, 0}, {40, 64, 7, 0}, {800, 48, 7, 0}, {40, 200, 7, 0}}};
	q1wmr_hal_exposure(&e, 400, 64);
	CHECK(e.cam[0].us == 400 && e.cam[0].gain16 == 64 && e.cam[0].other == 7);
	CHECK(e.cam[1].us == 400 && e.cam[1].gain16 == 64);
	CHECK(e.cam[2].us == 800 && e.cam[2].gain16 == 64);
	CHECK(e.cam[3].us == 400 && e.cam[3].gain16 == 200);
	if (!fails)
		printf("q1wmrhal: all checks passed\n");
	return fails ? 1 : 0;
}
