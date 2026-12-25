// test_stream_pace.c: Steam's 2D stream client against SteamVR's frames (quest1_stream_pace.h). Exits non-zero on a failure.
#include "quest1_stream_pace.h"

#include <stdio.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); \
			fails++; \
		} \
	} while (0)

#define MS 1000000ull

// Ten seconds of a client: a picture every 1/60 s from the PC, each turn takes the newest one, work_ns to draw it and hand it over, then the wait for
// a frame of the panels at hz. Returns the pictures shown. rule: with quest1_stream_pace.h's, else each wait is done, as SDL does.
static unsigned run(double hz, uint64_t work_ns, bool rule, struct q1_stream_pace *p)
{
	const uint64_t period = (uint64_t)(1e9 / hz), picture = 1000000000ull / 60, end = 10000 * MS;
	uint64_t t = 100 * MS, last = 0;
	unsigned shown = 0;
	*p = (struct q1_stream_pace){0};
	q1_stream_rate(p, (float)hz);
	q1_stream_report_over(p, t);
	while (t < end) {
		if (t / picture == last) { // nothing new: until it comes
			t = (last + 1) * picture;
			continue;
		}
		last = t / picture;
		const uint64_t from = t;
		t += work_ns;
		q1_stream_picture(p, from, t);
		shown++;
		const bool wait = !rule || q1_stream_waits(p, t);
		const uint64_t w = t;
		if (wait)
			t = (t / period + 1) * period;
		q1_stream_waited(p, wait, w, t);
	}
	return shown;
}

int main(void)
{
	struct q1_stream_pace p;

	// a turn of 12 ms fits in the 16.7 of a picture: all of them are shown, where the wait lost some
	const unsigned before = run(90, 12 * MS, false, &p), after = run(90, 12 * MS, true, &p);
	printf("90 Hz, 12 ms a picture: %u of 594 shown with every wait, %u with the rule\n", before, after);
	CHECK(before < 500);
	CHECK(after >= 588);
	CHECK(p.held[2] + p.held[3] + p.held[4] == 0); // 60 in 90: one refresh or two
	CHECK(p.passed > 0);

	// a fast client still makes no more pictures than the panels show, at any rate: back to back, each wait is done
	const double rates[] = {60, 72, 80, 90, 104};
	for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
		p = (struct q1_stream_pace){0};
		q1_stream_rate(&p, (float)rates[i]);
		const uint64_t period = (uint64_t)(1e9 / rates[i]);
		uint64_t t = MS;
		unsigned turns = 0;
		while (t < 1000 * MS) {
			t += 1 * MS;
			const bool wait = q1_stream_waits(&p, t);
			CHECK(wait);
			const uint64_t w = t;
			if (wait)
				t = (t / period + 1) * period;
			q1_stream_waited(&p, wait, w, t);
			turns++;
		}
		CHECK(turns <= (unsigned)(rates[i] + 1));
		CHECK(run(rates[i], 3 * MS, true, &p) + 6 >= run(rates[i], 3 * MS, false, &p)); // never fewer than before
	}

	// a rate that is not known, or makes no sense: as before
	q1_stream_rate(&p, 0);
	p.back_ns = 1;
	CHECK(q1_stream_waits(&p, 1000 * MS));
	q1_stream_rate(&p, 1e9f);
	CHECK(!p.period_ns);

	// how long the pictures stay: 1, 2 and 7 refreshes
	p = (struct q1_stream_pace){0};
	q1_stream_rate(&p, 100);
	q1_stream_picture(&p, 9 * MS, 10 * MS);
	q1_stream_picture(&p, 19 * MS, 20 * MS);
	q1_stream_picture(&p, 36 * MS, 41 * MS);
	q1_stream_picture(&p, 109 * MS, 111 * MS);
	CHECK(p.pictures == 4 && p.held[0] == 1 && p.held[1] == 1 && p.held[4] == 1);
	CHECK(p.give_max_ns == 5 * MS && p.give_ns == 9 * MS);
	q1_stream_report_over(&p, 111 * MS);
	CHECK(!p.pictures && !p.held[4] && p.shown_ns == 111 * MS);

	if (!fails)
		printf("ok\n");
	return fails != 0;
}
