// cc -Wall -Wextra -o /tmp/t test_games_pace.c && /tmp/t
#include <assert.h>
#include <math.h>

#include "quest1_games_pace.h"

//! Pictures that take `work` seconds (and one in `odd` half as long again) on panels of 1 / `period`: how many did not stay for `every` refreshes
static int uneven(struct pace p, double period, double work, int odd, int *shown)
{
	double now = 5, last = 0;
	int bad = 0;
	*shown = 0;
	for (int i = 0; i < 2000; i++) {
		const uint64_t n = (uint64_t)(now / period);
		now += pace_wait(&p, now, 1000 + n, now - (double)n * period);
		now += work * (odd && i % odd == 0 ? 1.5 : 1);
		const double up = ceil(now / period - 1e-9); // on the panels with the next refresh
		if (i > 200)
			bad += fabs(up - last - (p.every ? p.every : 2)) > .5, ++*shown;
		last = up;
	}
	return bad;
}

int main(void)
{
	int n;
	assert(pace_of("2").every == 2 && pace_of("2").phase == 0 && pace_of("3:80").every == 3 && fabs(pace_of("3:80").phase - .008) < 1e-9);
	assert(!pace_of(NULL).every && !pace_of("").every && !pace_of("0").every && !pace_of("9").every && !pace_of("2x").every && !pace_of("2:80x").every);
	const double p60 = 1 / 59.85, p72 = 1 / 71.8;
	assert(uneven(pace_of("2"), p60, .026, 0, &n) == 0 && n > 1700);  // fits into two refreshes: each stays for two
	assert(uneven(pace_of("2:20"), p60, .026, 0, &n) == 0);           // begun later, still in time
	assert(uneven((struct pace){0}, p60, .026, 0, &n) > n / 4);       // and without it many do not
	assert(uneven(pace_of("3"), p72, .035, 0, &n) == 0);
	assert(uneven(pace_of("2"), p60, .026, 50, &n) <= 2 * (n / 50 + 1)); // one that is late costs itself and at most its neighbour
	struct pace p = pace_of("2");
	assert(pace_wait(&p, 1, 5, -1) == 0 && pace_wait(&p, 1, 5, .5) == 0); // SteamVR does not know
	for (int i = 0; i < 300; i++) // never long, whatever the count does
		assert(pace_wait(&p, 1 + i * .016, i % 7 ? (uint64_t)i * 977 : 0, .001) < .1);
	// the search: only two of the eight moments are good. It ends at one of them and stays there
	struct pace s = pace_of("2");
	assert(s.search && !pace_of("2:80").search && !pace_learn(&s, 3)); // (the refresh's length is not known yet)
	s.period = p60;
	for (int i = 0; i < 3000; i++)
		pace_learn(&s, s.at == 1 || s.at == 2 ? 2 : i % 2 ? 1 : 3);
	assert((s.at == 1 || s.at == 2) && s.good && fabs(s.phase - s.at * p60 / 8) < 1e-9);
	const unsigned found = s.at;
	for (int i = 0; i < 30; i++) // a turn of the head
		pace_learn(&s, 3);
	for (int i = 0; i < 300; i++)
		pace_learn(&s, 2);
	assert(s.at == found);
	for (int i = 0; i < 8 * 38 + 100; i++) // nothing is good: the best of them, for a while
		pace_learn(&s, s.at == 5 ? 2 + (i % 3 == 0) : 3);
	assert(s.at == 5 && s.rest);
	puts("pace: fine");
	return 0;
}
