/* q1hands_asked.h: hands that were asked for and do not come are asked for again, then the tracking is started again. */
#include "q1hands_asked.h"

#include <stdio.h>

static int fails;
#define CHECK(what, ok) do { if (!(ok)) { printf("FAILED: %s\n", what); fails++; } } while (0)
#define MS 1000000LL

struct seen { int asks, repairs; int64_t repaired_at; };

/* `secs` of updates at 30 Hz; the hands are there from `there_ms` on (-1: never) */
static struct seen run(struct q1hands_asked *a, int secs, int there_ms, int tracked)
{
	static int64_t start = 1000; /* the clock goes on from one run to the next */
	struct seen s = {0, 0, -1};
	start += 1000000;
	for (int64_t t = 0; t < secs * 1000LL; t += 33) {
		enum q1hands_asked_do d = q1hands_asked_step(a, (start + t) * MS, 1, there_ms >= 0 && t >= there_ms, tracked);
		s.asks += d == Q1HANDS_ASK_AGAIN;
		if (d == Q1HANDS_REPAIR && s.repairs++ == 0)
			s.repaired_at = t;
	}
	return s;
}

int main(void)
{
	struct q1hands_asked a = {0, 0, 0};
	struct seen s = run(&a, 60, 600, 1);
	CHECK("taken up in 0.6 s, as always: nothing done", s.asks == 0 && s.repairs == 0);
	a = (struct q1hands_asked){0, 0, 0};
	s = run(&a, 60, 2600, 1);
	CHECK("the store refused at first: asked again, no restart", s.asks == 1 && s.repairs == 0);
	a = (struct q1hands_asked){0, 0, 0};
	s = run(&a, 240, -1, 1);
	CHECK("never taken up: started again after 6 s", s.repairs >= 1 && s.repaired_at > 5900 && s.repaired_at < 6500);
	CHECK("... twice in a boot at most", s.repairs == Q1HANDS_REPAIRS);
	s = run(&a, 240, -1, 1);
	CHECK("... and not again after it, still asked for", s.repairs == 0 && s.asks > 100);
	a = (struct q1hands_asked){0, 0, 0};
	s = run(&a, 60, -1, 0);
	CHECK("no head tracking (asleep, not started): nothing to tell", s.asks == 0 && s.repairs == 0);
	CHECK("not asked for: nothing", q1hands_asked_step(&a, 9000 * MS, 0, 0, 1) == Q1HANDS_FINE && !a.since);
	int64_t since = 0;
	int again = 0, normal = 0;
	for (int64_t t = 0; t < 4000; t += 33)
		again += q1hands_left_on(&since, (20000 + t) * MS, 1, 1);
	CHECK("given up but still there: said again every 1.5 s", again == 2);
	since = 0;
	for (int64_t t = 0; t < 4000; t += 33)
		normal += q1hands_left_on(&since, (30000 + t) * MS, 1, t < 600);
	for (int64_t t = 0; t < 4000; t += 33)
		normal += q1hands_left_on(&since, (40000 + t) * MS, 0, 1);
	CHECK("gone in 0.6 s, or asked for: nothing", normal == 0);
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
