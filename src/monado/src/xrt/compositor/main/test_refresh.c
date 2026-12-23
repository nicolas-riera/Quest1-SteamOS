// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// Unit test of quest1_refresh.h: which rates the panels take, the vsyncs' period through a change of rate, and the way
// back to 72 when 90 does not hold. Build: gcc -std=gnu11 -O2 test_refresh.c -o test_refresh
#include "quest1_refresh.h"

#include <math.h>
#include <stdio.h>

static int fails;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			fails++; \
			printf("%s:%d: %s\n", __FILE__, __LINE__, #c); \
		} \
	} while (0)

#define MS 1000000ll

//! A headset: its panels, the kernel's side of the rate, and quest1_refresh's
struct sim
{
	struct q1_refresh r;
	int64_t now, applied_ns;
	uint32_t kernel, panels; //!< the rate written, the one they run at
	bool stuck;              //!< the kernel takes no rate
	int underruns_step;      //!< underruns every 100 ms at 90
	int64_t underruns;
	bool no_te;    //!< the kernel gives no time for the panel's frame signal
	bool dark;     //!< the panel stops at 90
	int64_t te;
	int writes;
	bool tried; //!< the file is there
	bool failed;
};

static void
run(struct sim *s, uint32_t want, bool on, bool worn, int64_t ns)
{
	const int64_t lit = s->now + 400 * MS; // the panels' first signals come a while after they are lit
	for (int64_t end = s->now + ns; s->now < end; s->now += 100 * MS) {
		if (on && !s->stuck && s->now - s->applied_ns >= 100 * MS) {
			s->panels = s->kernel;
		}
		if (on && s->panels == Q1D_HZ_HIGH) {
			s->underruns += s->underruns_step;
		}
		if (on && (s->now >= lit || s->te > lit - 1000 * MS) && !(s->dark && s->panels == Q1D_HZ_HIGH)) {
			s->te = s->now - 5 * MS;
		}
		const int d = q1_refresh_step(&s->r, s->now, want, s->panels, on, worn, s->underruns, s->no_te ? 0 : s->te);
		if (d & Q1_REFRESH_TRIED) {
			CHECK(d & Q1_REFRESH_WRITE);
			CHECK(s->r.asked == Q1D_HZ_HIGH);
			s->tried = true;
		}
		if (d & Q1_REFRESH_WRITE) {
			CHECK(on);
			CHECK(s->r.asked == Q1D_HZ_BASE || s->tried || s->r.trusted);
			s->kernel = s->r.asked;
			s->applied_ns = s->now;
			s->writes++;
		}
		if (d & Q1_REFRESH_FAIL) {
			s->failed = true;
		}
		if (d & Q1_REFRESH_TRUST) {
			s->tried = false;
		}
	}
}

static struct sim
headset(uint32_t high)
{
	struct sim s = {.now = 1000 * MS, .kernel = Q1D_HZ_BASE, .panels = Q1D_HZ_BASE};
	q1_refresh_start(&s.r, high, Q1D_HZ_BASE, false);
	return s;
}

static void
test_panels(void)
{
	// the development headset's file, with and without the kernel's patch, and AUO's panels
	CHECK(q1_refresh_high("pu_en=0\nmin_w=0\ndyn_fps_en=1\nmin_fps=60\nmax_fps=90\npanel_name=Dual Samsung\n") == Q1D_HZ_HIGH);
	CHECK(q1_refresh_high("pu_en=0\nmin_w=0\ndyn_fps_en=1\nmin_fps=60\nmax_fps=72\npanel_name=Dual Samsung\n") == 0);
	CHECK(q1_refresh_high("pu_en=0\nmin_w=0\ndyn_fps_en=0\nmin_fps=72\nmax_fps=72\npanel_name=Dual AUO\n") == 0);
	CHECK(q1_refresh_high("dyn_fps_en=0\nmax_fps=90\n") == 0);
	CHECK(q1_refresh_high("") == 0);
	CHECK(q1_refresh_underruns("mdp:\nintf3: play: 00000000 \tvsync: 00045940 \tunderrun: 00000003\nuser_bl: 00000000\n"
	                           "intf2: play: 00000000 \tvsync: 00000000 \tunderrun: 00000014\n") == 17);
	CHECK(q1_refresh_underruns("mdp:\n") == -1);
	CHECK(fabs(1e9 / (double)q1d_real_period_ns(72) - 71.82) < 0.01);
	CHECK(fabs(1e9 / (double)q1d_real_period_ns(90) - 89.77) < 0.01); // as others measured it
	CHECK(q1d_period_ok(q1d_real_period_ns(72)) && q1d_period_ok(q1d_real_period_ns(90)) && !q1d_period_ok(0));
}

static void
test_change(void)
{
	// nothing asked: nothing done, for ever
	struct sim s = headset(Q1D_HZ_HIGH);
	run(&s, 0, true, true, 60000 * MS);
	run(&s, Q1D_HZ_BASE, true, true, 60000 * MS);
	CHECK(s.writes == 0 && !s.tried);
	// 90 and back
	run(&s, Q1D_HZ_HIGH, true, true, 1000 * MS);
	CHECK(s.panels == Q1D_HZ_HIGH && s.writes == 1 && s.tried);
	run(&s, Q1D_HZ_BASE, true, true, 1000 * MS);
	CHECK(s.panels == Q1D_HZ_BASE && s.writes == 2);
	CHECK(s.tried); // worn at 90 for a second only: still on trial
	run(&s, Q1D_HZ_HIGH, true, true, 20000 * MS);
	CHECK(s.tried);
	run(&s, Q1D_HZ_HIGH, true, false, 60000 * MS); // on a table it proves nothing
	CHECK(s.tried);
	run(&s, Q1D_HZ_HIGH, true, true, 12000 * MS);
	CHECK(!s.tried && s.writes == 3);
	run(&s, Q1D_HZ_BASE, true, true, 1000 * MS);
	run(&s, Q1D_HZ_HIGH, true, true, 1000 * MS);
	CHECK(!s.tried && s.panels == Q1D_HZ_HIGH && !s.failed);
	// known to be good from an earlier start: no trial
	struct sim known = headset(Q1D_HZ_HIGH);
	q1_refresh_start(&known.r, Q1D_HZ_HIGH, Q1D_HZ_BASE, true);
	run(&known, Q1D_HZ_HIGH, true, true, 1000 * MS);
	CHECK(!known.tried && known.panels == Q1D_HZ_HIGH);
	// a client that does not say (an older layer) changes nothing
	run(&s, 0, true, true, 5000 * MS);
	CHECK(s.panels == Q1D_HZ_HIGH && s.writes == 5);
}

static void
test_not_offered(void)
{
	struct sim s = headset(0);
	run(&s, Q1D_HZ_HIGH, true, true, 60000 * MS);
	CHECK(s.writes == 0 && s.panels == Q1D_HZ_BASE);
	// a rate nobody declared
	s = headset(Q1D_HZ_HIGH);
	run(&s, 120, true, true, 60000 * MS);
	CHECK(s.writes == 0 && s.panels == Q1D_HZ_BASE);
}

static void
test_off(void)
{
	// the panels off: nothing is written until they are lit, and the time does not count against the rate
	struct sim s = headset(Q1D_HZ_HIGH);
	run(&s, Q1D_HZ_HIGH, false, false, 60000 * MS);
	CHECK(s.writes == 0);
	run(&s, Q1D_HZ_HIGH, true, true, 200 * MS);
	CHECK(s.writes == 1);
	s.applied_ns = s.now + 3600000 * MS; // taken off before the kernel took it
	run(&s, Q1D_HZ_HIGH, false, false, 3600000 * MS);
	run(&s, Q1D_HZ_HIGH, true, true, 5000 * MS);
	CHECK(s.panels == Q1D_HZ_HIGH && !s.failed && s.writes == 1);
}

static void
test_failures(void)
{
	// the kernel does not take it
	struct sim s = headset(Q1D_HZ_HIGH);
	s.stuck = true;
	run(&s, Q1D_HZ_HIGH, true, true, 10000 * MS);
	CHECK(s.failed && s.kernel == Q1D_HZ_BASE && s.tried);
	// the display engine cannot feed them: back within a second, and not again however long it is asked for
	s = headset(Q1D_HZ_HIGH);
	s.underruns_step = 9;
	run(&s, Q1D_HZ_HIGH, true, true, 1000 * MS);
	CHECK(s.failed && s.panels == Q1D_HZ_BASE);
	run(&s, Q1D_HZ_HIGH, true, true, 600000 * MS);
	CHECK(s.panels == Q1D_HZ_BASE && s.writes == 2);
	run(&s, 0, true, true, 10000 * MS);
	CHECK(s.panels == Q1D_HZ_BASE && s.writes == 2);
	// the panel no longer runs, though the display engine is content: back within a second or so
	s = headset(Q1D_HZ_HIGH);
	s.dark = true;
	run(&s, Q1D_HZ_BASE, true, true, 3000 * MS);
	run(&s, Q1D_HZ_HIGH, true, true, 1500 * MS);
	CHECK(s.failed && s.panels == Q1D_HZ_BASE);
	// where its signal is not to be had, it says nothing
	s = headset(Q1D_HZ_HIGH);
	s.no_te = true;
	run(&s, Q1D_HZ_BASE, true, true, 3000 * MS);
	run(&s, Q1D_HZ_HIGH, true, true, 60000 * MS);
	CHECK(!s.failed && s.panels == Q1D_HZ_HIGH);
	// taken off and put on again: the signal's pause is no failure
	s = headset(Q1D_HZ_HIGH);
	run(&s, Q1D_HZ_BASE, true, true, 3000 * MS);
	run(&s, Q1D_HZ_HIGH, true, true, 5000 * MS);
	run(&s, Q1D_HZ_HIGH, false, false, 60000 * MS);
	run(&s, Q1D_HZ_HIGH, true, true, 5000 * MS);
	CHECK(!s.failed && s.panels == Q1D_HZ_HIGH);
	// one underrun now and then is no failure
	s = headset(Q1D_HZ_HIGH);
	for (int i = 0; i < 360; i++) {
		s.underruns++;
		run(&s, Q1D_HZ_HIGH, true, true, 10000 * MS);
	}
	CHECK(!s.failed && s.panels == Q1D_HZ_HIGH);
	// something puts the panels back to 72: asked again; once it does not take it any more, 72
	s.kernel = s.panels = Q1D_HZ_BASE;
	run(&s, Q1D_HZ_HIGH, true, true, 3000 * MS);
	CHECK(s.panels == Q1D_HZ_HIGH && !s.failed);
	s.panels = Q1D_HZ_BASE;
	s.stuck = true;
	run(&s, Q1D_HZ_HIGH, true, true, 10000 * MS);
	CHECK(s.failed && s.r.asked == Q1D_HZ_BASE);
	// the way back does not take at first: insisted on
	s = headset(Q1D_HZ_HIGH);
	run(&s, Q1D_HZ_HIGH, true, true, 1000 * MS);
	s.stuck = true;
	run(&s, Q1D_HZ_BASE, true, true, 4000 * MS);
	CHECK(s.panels == Q1D_HZ_HIGH);
	s.stuck = false;
	run(&s, Q1D_HZ_BASE, true, true, 2000 * MS);
	CHECK(s.panels == Q1D_HZ_BASE && !s.failed);
}

static void
test_period(void)
{
	struct q1_vsync_est e;
	q1_vsync_start(&e, Q1D_HZ_BASE, 0);
	uint64_t count = 0;
	int64_t ts = 5000 * MS;
	unsigned seed = 7;
	const double real[2] = {13924000.0, 11139200.0};
	double t = (double)ts;
	uint64_t made = 0;
	for (int half = 0; half < 4; half++) {
		for (int i = 0; i < 2000; i++) {
			// the thread misses some, and a timestamp is off by up to 60 us; never within the change itself
			t += real[half & 1];
			made++;
			seed = seed * 1664525u + 1013904223u;
			if (i > 10 && (seed >> 16) % 50 == 0) {
				continue;
			}
			ts = (int64_t)t + (int64_t)((seed >> 8) % 120000) - 60000;
			count += q1_vsync_add(&e, ts);
			if (i > Q1_VSYNC_OTHER) {
				CHECK(e.hz == (half & 1 ? Q1D_HZ_HIGH : Q1D_HZ_BASE));
				CHECK(fabs(e.period - real[half & 1]) < real[half & 1] * 0.01);
			}
		}
		CHECK(fabs(e.period - real[half & 1]) < real[half & 1] * 0.001);
	}
	CHECK(count + 5 >= made && count <= made + 5);
	// four periods at 72 take as long as five at 90: no change of rate
	q1_vsync_start(&e, Q1D_HZ_BASE, 13925000);
	CHECK(e.period == 13925000);
	ts = 1000 * MS;
	q1_vsync_add(&e, ts);
	for (int i = 0; i < 20; i++) {
		CHECK(q1_vsync_add(&e, ts += 4 * 13924000) == 4);
	}
	CHECK(e.hz == Q1D_HZ_BASE);
	// the last run's estimate of the other rate is not taken
	q1_vsync_start(&e, Q1D_HZ_HIGH, 13925000);
	CHECK(e.period == (double)q1d_real_period_ns(Q1D_HZ_HIGH));
	// the panels off for a minute
	ts += 60000 * MS;
	q1_vsync_start(&e, Q1D_HZ_BASE, 0);
	q1_vsync_add(&e, 1000 * MS);
	q1_vsync_add(&e, ts);
	CHECK(e.hz == Q1D_HZ_BASE && e.period == (double)q1d_real_period_ns(Q1D_HZ_BASE));
}

int
main(void)
{
	test_panels();
	test_change();
	test_not_offered();
	test_off();
	test_failures();
	test_period();
	if (fails == 0) {
		printf("ok\n");
	}
	return fails != 0;
}
