// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// Unit test of quest1_refresh.h: which rates the panels take, the vsyncs' period through a change of rate, and the way
// back to 72 when a rate does not hold. Build: gcc -std=gnu11 -O2 test_refresh.c -o test_refresh -lm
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
//! msm_fb_panel_info, cut: Samsung's panels with both patches, with the first, with none, AUO's with panel-60hz.patch and without
#define BOTH "pu_en=0\nmin_w=0\ndyn_fps_en=1\nmin_fps=60\nmax_fps=90\npanel_name=Dual Samsung video mode dsi panel\ndyn_bitclk_en=0\npower_on_fps=104\n"
#define ONLY90 "pu_en=0\nmin_w=0\ndyn_fps_en=1\nmin_fps=60\nmax_fps=90\npanel_name=Dual Samsung video mode dsi panel\ndyn_bitclk_en=0\n"
#define META "pu_en=0\nmin_w=0\ndyn_fps_en=1\nmin_fps=60\nmax_fps=72\npanel_name=Dual Samsung video mode dsi panel\ndyn_bitclk_en=0\n"
#define AUO "pu_en=0\nmin_w=0\ndyn_fps_en=1\nmin_fps=60\nmax_fps=72\npanel_name=Dual AUO video mode dsi panel w/ DSC+SPR\ndyn_bitclk_en=0\npower_on_fps=0\n"
#define AUO72 "pu_en=0\nmin_w=0\ndyn_fps_en=0\nmin_fps=0\nmax_fps=0\npanel_name=Dual AUO video mode dsi panel w/ DSC+SPR\ndyn_bitclk_en=0\npower_on_fps=0\n"

//! A headset: its panels, the kernel's side of the rate, and quest1_refresh's
struct sim
{
	struct q1_refresh r;
	int64_t now, applied_ns;
	uint32_t kernel, panels; //!< the rate written, the one they run at
	bool stuck;              //!< the kernel takes no rate
	int64_t up_ns;           //!< since when the panels are lit, 0: not
	int64_t deaf_ns;         //!< the kernel drops what is written before they have been lit that long, and says it took it
	int lose;                //!< so many live writes are lost, whenever they come
	uint32_t bad_hz;         //!< the rate that goes wrong:
	int underruns_step;      //!< ... underruns every 100 ms,
	bool dark;               //!< ... or the panel stops
	int64_t underruns;
	int wrong;  //!< so many power-ups go wrong: 90 underruns every 100 ms, at any rate, until the next one
	int no_link; //!< so many power-ups bring no picture: the vsyncs stay as they were, the panel gives no signal
	int resets;
	bool no_te; //!< the kernel gives no time for the panel's frame signal
	int64_t te;
	int writes, powers;
	bool trial; //!< the file is there
	bool failed;
};

static void
run(struct sim *s, uint32_t want, bool on, bool worn, int64_t ns)
{
	const int64_t lit = s->now + 400 * MS; // the panels' first signals come a while after they are lit
	for (int64_t end = s->now + ns; s->now < end; s->now += 100 * MS) {
		if (on && !s->stuck && s->no_link == 0 && s->now - s->applied_ns >= 100 * MS) {
			s->panels = s->kernel;
		}
		const bool wrong = s->bad_hz != 0 && s->panels == s->bad_hz;
		if (on && wrong) {
			s->underruns += s->underruns_step;
		}
		if (on && s->wrong > 0) {
			s->underruns += 90;
		}
		if (on && s->no_link == 0 && (s->now >= lit || s->te > lit - 1000 * MS) && !(s->dark && wrong)) {
			s->te = s->now - 5 * MS;
		}
		s->up_ns = on ? (s->up_ns != 0 ? s->up_ns : s->now) : 0;
		const uint32_t before = s->kernel;
		const int d =
		    q1_refresh_step(&s->r, s->now, want, s->panels, on, worn, s->underruns, s->no_te ? 0 : s->te);
		const uint32_t hz = q1_refresh_hz(&s->r);
		if (d != 0) {
			CHECK(on || (d == Q1_REFRESH_POWER && (hz == Q1D_HZ_BASE || (s->r.trusted & 1u << s->r.now) != 0)));
			CHECK((d & (Q1_REFRESH_WRITE | Q1_REFRESH_POWER)) != (Q1_REFRESH_WRITE | Q1_REFRESH_POWER));
		}
		if (d & Q1_REFRESH_TRIAL) {
			CHECK(d & (Q1_REFRESH_WRITE | Q1_REFRESH_POWER));
			CHECK(hz != Q1D_HZ_BASE);
			s->trial = true;
		}
		if (d & (Q1_REFRESH_WRITE | Q1_REFRESH_POWER)) {
			CHECK(hz == Q1D_HZ_BASE || s->trial || (s->r.trusted & 1u << s->r.now) != 0);
			if (d & Q1_REFRESH_WRITE) {
				// the kernel refuses it on the faster link, and never takes 104 live
				CHECK(hz != 104);
				if (before != 104 && s->now - s->up_ns >= s->deaf_ns && s->lose == 0) {
					s->kernel = hz;
				}
				s->lose -= s->lose > 0;
				s->writes++;
			} else {
				CHECK(hz == 104 || hz == Q1D_HZ_BASE); // the two a power-up can bring
				s->kernel = hz;
				s->powers++;
				s->wrong -= s->wrong > 0;
				s->no_link -= s->no_link > 0;
				s->resets += (d & Q1_REFRESH_RESET) != 0;
			}
			s->applied_ns = s->now;
		}
		if (d & Q1_REFRESH_FAIL) {
			CHECK(hz == Q1D_HZ_BASE);
			s->failed = true;
		}
		if (d & Q1_REFRESH_TRUST) {
			s->trial = false;
		}
	}
}

static struct sim
headset(const char *info)
{
	struct sim s = {.now = 1000 * MS, .kernel = Q1D_HZ_BASE, .panels = Q1D_HZ_BASE};
	q1_refresh_start(&s.r, info, Q1D_HZ_BASE, 0);
	return s;
}

static void
test_panels(void)
{
	uint32_t r[Q1D_RATES], l[Q1D_RATES];
	CHECK(q1_refresh_rates(BOTH, r, l) == 5 && r[0] == 72 && r[1] == 60 && r[2] == 80 && r[3] == 90 && r[4] == 104);
	CHECK(l[0] == 0 && l[1] == 0 && l[2] == 0 && l[3] == 0 && l[4] == 1);
	CHECK(q1_refresh_rates(ONLY90, r, l) == 4 && r[1] == 60 && r[2] == 80 && r[3] == 90 && r[4] == 0);
	CHECK(q1_refresh_rates(META, r, l) == 2 && r[0] == 72 && r[1] == 60 && r[2] == 0);
	CHECK(q1_refresh_rates(AUO, r, l) == 2 && r[0] == 72 && r[1] == 60 && r[2] == 0 && l[1] == 0);
	CHECK(q1_refresh_rates(AUO72, r, l) == 1 && r[1] == 0);
	CHECK(q1_refresh_rates("dyn_fps_en=1\nmin_fps=72\nmax_fps=72\n", r, l) == 1);
	// Meta's own rate for Samsung's panels, and nothing else is
	CHECK(q1_refresh_declared(BOTH, 60) && q1_refresh_declared(META, 60) && !q1_refresh_declared(AUO, 60) && !q1_refresh_declared("", 60));
	CHECK(!q1_refresh_declared(BOTH, 80) && !q1_refresh_declared(BOTH, 90) && !q1_refresh_declared(BOTH, 104));
	CHECK(q1_refresh_rates("dyn_fps_en=0\nmax_fps=90\npower_on_fps=104\n", r, l) == 1);
	CHECK(q1_refresh_rates("", r, l) == 1);
	CHECK(q1_refresh_underruns("mdp:\nintf3: play: 00000000 \tvsync: 00045940 \tunderrun: 00000003\nuser_bl: 00000000\n"
	                           "intf2: play: 00000000 \tvsync: 00000000 \tunderrun: 00000014\n") == 17);
	CHECK(q1_refresh_underruns("mdp:\n") == -1);
	CHECK(fabs(1e9 / (double)q1d_real_period_ns(72) - 71.82) < 0.01);
	CHECK(fabs(1e9 / (double)q1d_real_period_ns(90) - 89.775) < 0.01); // measured 2026-12-23
	CHECK(fabs(1e9 / (double)q1d_real_period_ns(104) - 103.74) < 0.01);
	CHECK(fabs(1e9 / (double)q1d_real_period_ns(80) - 79.80) < 0.01);
	CHECK(fabs(1e9 / (double)q1d_real_period_ns(60) - 59.85) < 0.01);
	for (int i = 0; i < 5; i++) {
		const int64_t p = q1d_real_period_ns((uint32_t[]){72, 60, 80, 90, 104}[i]);
		CHECK(q1d_period_ok(p) && q1d_period_ok(p * 102 / 100)); // (as far off as an estimate goes)
	}
	CHECK(!q1d_period_ok(2 * q1d_real_period_ns(104)) && !q1d_period_ok(1000000000 / 50));
	CHECK(!q1d_period_ok(0));
	uint32_t up[Q1D_RATES];
	CHECK(q1d_rates_up((uint32_t[Q1D_RATES]){72, 60, 80, 90, 104}, up) == 5);
	CHECK(up[0] == 60 && up[1] == 72 && up[2] == 80 && up[3] == 90 && up[4] == 104);
	CHECK(q1d_rates_up((uint32_t[Q1D_RATES]){72, 60}, up) == 2 && up[0] == 60 && up[1] == 72);
	CHECK(q1d_rates_up((uint32_t[Q1D_RATES]){72}, up) == 1 && up[0] == 72);
}

static void
test_change(void)
{
	// nothing asked: nothing done, for ever
	struct sim s = headset(BOTH);
	run(&s, 0, true, true, 60000 * MS);
	run(&s, 72, true, true, 60000 * MS);
	CHECK(s.writes == 0 && s.powers == 0 && !s.trial);
	// 90 and back: live, never a power-up
	run(&s, 90, true, true, 1000 * MS);
	CHECK(s.panels == 90 && s.writes == 1 && s.trial);
	run(&s, 72, true, true, 1000 * MS);
	CHECK(s.panels == 72 && s.writes == 2);
	CHECK(s.trial); // worn at 90 for a second only: still on trial
	run(&s, 90, true, true, 20000 * MS);
	CHECK(s.trial);
	run(&s, 90, true, false, 60000 * MS); // on a table it proves nothing
	CHECK(s.trial);
	run(&s, 90, true, true, 12000 * MS);
	CHECK(!s.trial && s.writes == 3 && s.powers == 0);
	// 104: a power-up, on trial by itself whatever is known of 90
	run(&s, 104, true, true, 2000 * MS);
	CHECK(s.panels == 104 && s.powers == 1 && s.writes == 3 && s.trial);
	// back to 90: 72's power-up, then live
	run(&s, 90, true, true, 3000 * MS);
	CHECK(s.panels == 90 && s.powers == 2 && s.writes == 4);
	run(&s, 104, true, true, 35000 * MS);
	CHECK(s.panels == 104 && s.powers == 3 && !s.trial);
	run(&s, 72, true, true, 2000 * MS);
	CHECK(s.panels == 72 && s.powers == 4 && s.writes == 4 && !s.failed);
	// 80, between them: live from 72 and from 90, through 72's power-up from 104, and on trial by itself
	run(&s, 80, true, true, 1000 * MS);
	CHECK(s.panels == 80 && s.writes == 5 && s.trial);
	run(&s, 90, true, true, 1000 * MS);
	run(&s, 80, true, true, 35000 * MS);
	CHECK(s.panels == 80 && s.writes == 7 && s.powers == 4 && !s.trial);
	run(&s, 104, true, true, 2000 * MS);
	run(&s, 80, true, true, 3000 * MS);
	CHECK(s.panels == 80 && s.powers == 6 && s.writes == 8);
	run(&s, 72, true, true, 2000 * MS);
	CHECK(s.panels == 72 && s.powers == 6 && s.writes == 9 && !s.failed);
	// 60 on Samsung's panels: live as the others, and Meta's own, so never on trial
	run(&s, 60, true, true, 1000 * MS);
	CHECK(s.panels == 60 && s.writes == 10 && s.powers == 6 && !s.trial);
	run(&s, 104, true, true, 2000 * MS);
	run(&s, 60, true, true, 3000 * MS);
	CHECK(s.panels == 60 && s.writes == 11 && s.powers == 8 && !s.trial);
	run(&s, 72, true, true, 60000 * MS);
	CHECK(s.panels == 72 && s.writes == 12 && s.powers == 8 && !s.failed);
	// a client that does not say (an older layer) changes nothing
	run(&s, 90, true, true, 2000 * MS);
	run(&s, 0, true, true, 5000 * MS);
	CHECK(s.panels == 90 && s.writes == 13);
	// known to be good from an earlier start, 90 (bit 3) and not 104: a trial for 104 only
	s = headset(BOTH);
	q1_refresh_start(&s.r, BOTH, 72, 1u << 3);
	run(&s, 90, true, true, 1000 * MS);
	CHECK(!s.trial && s.panels == 90);
	run(&s, 104, true, true, 3000 * MS);
	CHECK(s.trial && s.panels == 104);
	// Monado started anew over panels at 104: they stay there
	s = headset(BOTH);
	s.kernel = s.panels = 104;
	q1_refresh_start(&s.r, BOTH, 104, 0);
	run(&s, 104, true, true, 10000 * MS);
	CHECK(s.panels == 104 && s.writes + s.powers == 0);
	// the wearer goes up and down as fast as the menu lets them
	s = headset(BOTH);
	for (int i = 0; i < 40; i++) {
		run(&s, (uint32_t[]){72, 104, 90, 104, 60, 80, 90, 60, 80}[i % 9], true, true, (100 + i * 70 % 900) * MS);
	}
	run(&s, 90, true, true, 6000 * MS);
	CHECK(!s.failed && s.panels == 90);
}

//! One choice, one change (worn, 2026-12-25): the choices of that session, second by second, on panels worn at every rate before
static void
test_one_choice(void)
{
	const uint32_t all = 1u << 1 | 1u << 2 | 1u << 3 | 1u << 4;
	struct sim s;
	// from any rate to any other: one change, with one dark moment if 104 is one of the two and none otherwise. The rates below 104 are live, so
	// 104 to 90 is the power-up and then a write nobody sees, soon after it
	const uint32_t hz[] = {72, 60, 80, 90, 104};
	for (int a = 0; a < 5; a++) {
		for (int b = 0; b < 5; b++) {
			s = headset(BOTH);
			q1_refresh_start(&s.r, BOTH, 72, all);
			run(&s, hz[a], true, true, 10000 * MS);
			s.powers = s.writes = 0;
			run(&s, hz[b], true, true, hz[a] == 104 || hz[b] == 104 ? 2300 * MS : 700 * MS);
			CHECK(s.panels == hz[b]);
			run(&s, hz[b], true, true, 60000 * MS);
			CHECK(s.panels == hz[b] && s.resets == 0);
			CHECK(s.powers == (a != b && (hz[a] == 104 || hz[b] == 104)));
			CHECK(s.writes == (a != b && hz[b] != 104 && !(hz[a] == 104 && hz[b] == 72)));
		}
	}
	// 13:24:37 to :45, a list gone through, one to two seconds at each: 104, 90, 80, 72, 60, 90. It was 2 dark moments of the panels
	// and 9 of SteamVR's own; 104 was stopped at for 1.6 s, so it still comes and goes. Quicker, nobody sees a thing
	const struct { uint32_t hz; int ms; } list[] = {{104, 1560}, {90, 1700}, {80, 1350}, {72, 780}, {60, 1690}, {90, 10000}};
	for (int quick = 0; quick < 2; quick++) {
		s = headset(BOTH);
		q1_refresh_start(&s.r, BOTH, 72, all);
		run(&s, 90, true, true, 5000 * MS);
		s.powers = s.writes = 0;
		for (unsigned i = 0; i < sizeof(list) / sizeof(list[0]); i++) {
			run(&s, list[i].hz, true, true, (i == 5 ? list[i].ms : quick ? 300 : list[i].ms) * MS);
		}
		CHECK(s.panels == 90 && s.powers <= (quick ? 0 : 2));
		CHECK(!quick || s.writes == 0);
	}
	// SteamVR's word for a moment (its own 72 between an app and the next, a vrserver that ends): nothing
	s = headset(BOTH);
	q1_refresh_start(&s.r, BOTH, 72, all);
	run(&s, 104, true, true, 5000 * MS);
	s.powers = s.writes = 0;
	run(&s, 72, true, true, 1000 * MS);
	run(&s, 104, true, true, 20000 * MS);
	CHECK(s.powers + s.writes == 0 && s.panels == 104);
	// 104 as a stream starts, 53 underruns within a tenth of a second and none after (13:22:41): no second dark moment
	s = headset(BOTH);
	q1_refresh_start(&s.r, BOTH, 72, all);
	run(&s, 90, true, true, 5000 * MS);
	run(&s, 104, true, true, 2100 * MS);
	CHECK(s.panels == 104 && s.powers == 1);
	s.underruns += 53;
	run(&s, 104, true, true, 60000 * MS);
	CHECK(s.powers == 1 && s.resets == 0 && !s.failed);
	// the stream over, the headset off: 90 again as it is put on, without 104 first
	s.panels = 104;
	s.powers = s.writes = 0;
	run(&s, 90, false, false, 10000 * MS);
	CHECK(s.powers == 1 && s.writes == 0 && s.kernel == 72);
	run(&s, 90, true, true, 1000 * MS);
	CHECK(s.panels == 90 && s.powers == 1 && s.writes == 1);
	// and the other way round, to a rate it was worn at
	run(&s, 104, false, false, 10000 * MS);
	CHECK(s.powers == 2 && s.kernel == 104);
	run(&s, 104, true, true, 60000 * MS);
	CHECK(s.panels == 104 && s.powers == 2 && s.writes == 1 && !s.failed);
	// one nobody has worn here waits for somebody to see it
	s = headset(BOTH);
	run(&s, 104, false, false, 10000 * MS);
	CHECK(s.powers + s.writes == 0 && !s.trial);
	run(&s, 104, true, true, 5000 * MS);
	CHECK(s.panels == 104 && s.powers == 1 && s.trial);
}

static void
test_not_offered(void)
{
	const char *infos[] = {META, AUO, AUO72, ""};
	for (int i = 0; i < 4; i++) {
		struct sim s = headset(infos[i]);
		if (i > 1) {
			run(&s, 60, true, true, 60000 * MS);
		}
		run(&s, 80, true, true, 60000 * MS);
		run(&s, 90, true, true, 60000 * MS);
		run(&s, 104, true, true, 60000 * MS);
		CHECK(s.writes + s.powers == 0 && s.panels == 72);
	}
	struct sim s = headset(ONLY90);
	run(&s, 104, true, true, 60000 * MS);
	CHECK(s.writes + s.powers == 0 && s.panels == 72);
	run(&s, 120, true, true, 60000 * MS); // a rate nobody declared
	CHECK(s.writes + s.powers == 0);
}

//! 60 on AUO's panels: nobody has seen them at it, so it has the trial and the way back of the others
static void
test_auo(void)
{
	struct sim s = headset(AUO);
	run(&s, 72, true, true, 3000 * MS);
	run(&s, 60, true, true, 2000 * MS);
	CHECK(s.panels == 60 && s.writes == 1 && s.powers == 0 && s.trial);
	run(&s, 60, true, true, 35000 * MS);
	CHECK(!s.trial && !s.failed);
	run(&s, 72, true, true, 2000 * MS);
	CHECK(s.panels == 72 && s.writes == 2 && s.powers == 0);
	// worn at it before
	s = headset(AUO);
	q1_refresh_start(&s.r, AUO, 72, 1u << 1);
	run(&s, 60, true, true, 2000 * MS);
	CHECK(s.panels == 60 && !s.trial);
	// the panels do not follow, or the kernel does not, or the display engine cannot: 72 within two seconds, and 60 no more
	for (int how = 0; how < 3; how++) {
		s = headset(AUO);
		s.bad_hz = 60;
		s.dark = how == 0;
		s.stuck = how == 1;
		s.underruns_step = how == 2 ? 9 : 0;
		run(&s, 72, true, true, 3000 * MS);
		run(&s, 60, true, true, (how == 1 ? 7000 : 2300) * MS); // (a write that changed nothing is made again first)
		CHECK(s.failed && s.panels == 72 && s.trial);
		run(&s, 60, true, true, 60000 * MS);
		CHECK(s.panels == 72 && s.powers == 0 && s.writes == (how == 1 ? 2 + Q1_REFRESH_LOST : 2));
	}
}

static void
test_off(void)
{
	// the panels off: nothing is written until they are lit, and the time does not count against the rate
	for (int i = 0; i < 4; i++) {
		const uint32_t hz = (uint32_t[]){90, 104, 80, 60}[i];
		struct sim s = headset(BOTH);
		run(&s, hz, false, false, 60000 * MS);
		CHECK(s.writes + s.powers == 0);
		run(&s, hz, true, true, 600 * MS);
		CHECK(s.writes + s.powers == 1);
		s.applied_ns = s.now + 3600000 * MS; // taken off before the kernel took it
		run(&s, hz, false, false, 3600000 * MS);
		run(&s, hz, true, true, 5000 * MS);
		CHECK(s.panels == hz && !s.failed && s.writes + s.powers == 1);
		// taken off and put on again: the pause of the panel's signal is no failure
		run(&s, 72, true, true, 5000 * MS);
		run(&s, hz, true, true, 5000 * MS);
		run(&s, hz, false, false, 60000 * MS);
		run(&s, hz, true, true, 5000 * MS);
		CHECK(!s.failed && s.panels == hz);
	}
}

static void
test_failures(void)
{
	for (int i = 0; i < 3; i++) {
		const uint32_t hz = (uint32_t[]){90, 104, 80}[i], other = i ? 90 : 104;
		// the kernel does not take it
		struct sim s = headset(BOTH);
		s.stuck = true;
		run(&s, hz, true, true, (hz == 104 ? 180000 : 10000) * MS); // (104: power-ups in between, below)
		CHECK(s.failed && s.kernel == 72 && s.trial);
		// the display engine cannot feed them: back within a second of the change, and not again however long it is asked for
		s = headset(BOTH);
		s.bad_hz = hz;
		s.underruns_step = 9;
		run(&s, hz, true, true, (hz == 104 ? 2700 : 1600) * MS);
		CHECK(s.failed && s.panels == 72);
		run(&s, hz, true, true, 600000 * MS);
		CHECK(s.panels == 72 && s.writes + s.powers == 2);
		run(&s, 0, true, true, 10000 * MS);
		CHECK(s.panels == 72 && s.writes + s.powers == 2);
		// ... which says nothing of the other rate
		s.failed = false;
		run(&s, other, true, true, 40000 * MS);
		CHECK(!s.failed && s.panels == other);
		// the panel no longer runs, though the display engine is content: back within a second or so
		s = headset(BOTH);
		s.bad_hz = hz;
		s.dark = true;
		run(&s, 72, true, true, 3000 * MS);
		run(&s, hz, true, true, (hz == 104 ? 4900 : 2100) * MS); // (104: one more power-up first)
		CHECK(s.failed && s.panels == 72 && s.resets == (hz == 104));
		// where its signal is not to be had, it says nothing
		s = headset(BOTH);
		s.no_te = true;
		run(&s, 72, true, true, 3000 * MS);
		run(&s, hz, true, true, 60000 * MS);
		CHECK(!s.failed && s.panels == hz);
		// one underrun now and then is no failure
		s = headset(BOTH);
		for (int k = 0; k < 360; k++) {
			s.underruns++;
			run(&s, hz, true, true, 10000 * MS);
		}
		CHECK(!s.failed && s.panels == hz);
		// something puts the panels back to 72: asked again; once it does not take it any more, 72
		s.kernel = s.panels = 72;
		run(&s, hz, true, true, 3000 * MS);
		CHECK(s.panels == hz && !s.failed);
		s.panels = 72;
		s.stuck = true;
		run(&s, hz, true, true, (hz == 104 ? 180000 : 10000) * MS);
		CHECK(s.failed && q1_refresh_hz(&s.r) == 72);
		// the way back does not take at first: insisted on
		s = headset(BOTH);
		run(&s, hz, true, true, 2000 * MS);
		s.stuck = true;
		run(&s, 72, true, true, 8000 * MS);
		CHECK(s.panels == hz);
		s.stuck = false;
		run(&s, 72, true, true, 4000 * MS);
		CHECK(s.panels == 72 && !s.failed);
	}
	// something else brought the panels up at 104 while 72 is wanted: a live write is refused there, the power-up is not
	struct sim s = headset(BOTH);
	s.kernel = s.panels = 104;
	run(&s, 72, true, true, 8000 * MS);
	CHECK(s.panels == 72 && s.powers >= 1);
}

//! Asked for as the headset is put on, the display engine still coming up: the write was dropped, "90 Hz does not hold", and 90 was gone from
//! SteamVR's list until Monado started anew (worn, 2026-12-25)
static void
test_lost(void)
{
	for (int i = 0; i < 3; i++) {
		const uint32_t hz = (uint32_t[]){90, 80, 60}[i];
		struct sim s = headset(BOTH);
		s.deaf_ns = 150 * MS;
		run(&s, hz, false, false, 5000 * MS);
		run(&s, hz, true, true, 1000 * MS);
		CHECK(s.panels == hz && s.writes == 1 && !s.failed);
		// lost whatever the reason, as often as that: made again, the rate not blamed and still known to be good
		for (int lose = 1; lose <= Q1_REFRESH_LOST; lose++) {
			s = headset(BOTH);
			q1_refresh_start(&s.r, BOTH, 72, 1u << 3);
			run(&s, 72, true, true, 3000 * MS);
			s.lose = lose;
			run(&s, hz, true, true, 8000 * MS);
			CHECK(s.panels == hz && s.writes == 1 + lose && s.powers == 0 && !s.failed && s.r.failed == 0);
			CHECK(s.r.trusted & 1u << 3);
		}
	}
}

//! Meta's own 60 on Samsung's panels needs no trial, but it has the way back
static void
test_declared_fails(void)
{
	for (int how = 0; how < 3; how++) {
		struct sim s = headset(BOTH);
		s.bad_hz = 60;
		s.dark = how == 0;
		s.stuck = how == 1;
		s.underruns_step = how == 2 ? 9 : 0;
		run(&s, 72, true, true, 3000 * MS);
		run(&s, 60, true, true, 20000 * MS);
		CHECK(s.failed && s.panels == 72 && !s.trial);
		s.stuck = false;
		run(&s, 60, true, true, 60000 * MS);
		CHECK(s.panels == 72);
		s.failed = false;
		run(&s, 90, true, true, 3000 * MS);
		CHECK(s.panels == 90 && !s.failed);
	}
}

//! Panels that came up wrong (104 to 72, worn, 2026-12-23): powered down and up again by themselves, and no rate blamed for it
static void
test_came_up_wrong(void)
{
	// at 72: right again within a second
	struct sim s = headset(BOTH);
	run(&s, 72, true, true, 5000 * MS);
	s.wrong = 1;
	run(&s, 72, true, true, 1000 * MS);
	CHECK(s.wrong == 0 && s.resets == 1 && !s.failed);
	run(&s, 72, true, true, 60000 * MS);
	CHECK(s.powers == 1 && s.writes == 0 && s.panels == 72);
	// on the way from 104 to 90, both known to be good: 90 it is in the end, and still offered
	for (int late = 0; late < 2; late++) {
		s = headset(BOTH);
		q1_refresh_start(&s.r, BOTH, 72, 1u << 3 | 1u << 4);
		run(&s, 104, true, true, 5000 * MS);
		run(&s, late ? 72 : 90, true, true, 1600 * MS);
		CHECK(s.powers == 2);
		s.wrong = 1; // the power-up to 72
		run(&s, 90, true, true, 7000 * MS);
		CHECK(s.wrong == 0 && s.resets == 1 && !s.failed && s.panels == 90 && s.r.failed == 0);
	}
	// at 104
	s = headset(BOTH);
	q1_refresh_start(&s.r, BOTH, 72, 1u << 4);
	run(&s, 104, true, true, 5000 * MS);
	s.wrong = 1;
	run(&s, 104, true, true, 3000 * MS);
	CHECK(s.resets == 1 && !s.failed && s.panels == 104);
	// power-ups to 104 that bring no picture (about every other one when they follow each other, 2026-12-25): tried again, new rate or worn
	// before; then 72 for a while, and 104 comes by itself. It is never off the offer for that
	for (int known = 0; known < 2; known++) {
		for (int times = 1; times <= 15; times++) {
			s = headset(BOTH);
			q1_refresh_start(&s.r, BOTH, 72, known ? 1u << 3 | 1u << 4 : 1u << 3);
			run(&s, 90, true, true, 5000 * MS);
			s.no_link = times + 1; // (the first one ends as the panels are powered up for 104)
			run(&s, 104, true, true, 10000 * MS);
			CHECK(!s.failed && s.r.failed == 0 && (times > 3 || s.panels == 104));
			run(&s, 104, true, true, 90000 * MS);
			CHECK(!s.failed && s.r.failed == 0 && s.panels == 104);
			// and all is forgotten: the next bad one has its tries again
			CHECK(s.r.misses == 0 && s.r.rests == 0 && s.r.resting == 0);
		}
	}
	// while it rests, the others are there at once
	s = headset(BOTH);
	run(&s, 72, true, true, 5000 * MS);
	s.no_link = 5;
	run(&s, 104, true, true, 12000 * MS);
	CHECK(!s.failed && s.panels == 72 && s.r.rests == 1);
	run(&s, 90, true, true, 2000 * MS);
	CHECK(!s.failed && s.panels == 90);
	// never one vsync at it: given up in the end
	s = headset(BOTH);
	s.stuck = true;
	run(&s, 104, true, true, 180000 * MS);
	CHECK(s.failed && s.kernel == 72 && s.r.rests == 3);
	// it does not help: three times a minute, no more
	s = headset(BOTH);
	s.wrong = 1000;
	run(&s, 72, true, true, 55000 * MS);
	CHECK(s.resets == 3 && s.powers == 3);
	run(&s, 72, true, true, 60000 * MS);
	CHECK(s.resets == 6);
	// a rate worn before that no longer holds: tried again, then given up, and 72 is left alone
	s = headset(BOTH);
	q1_refresh_start(&s.r, BOTH, 72, 1u << 3);
	s.bad_hz = 90;
	s.underruns_step = 9;
	run(&s, 90, true, true, 20000 * MS);
	CHECK(s.failed && s.panels == 72 && s.resets == 3);
	run(&s, 90, true, true, 300000 * MS);
	CHECK(s.panels == 72 && s.resets == 3);
	// an underrun now and then at 72 is no reason
	s = headset(BOTH);
	s.bad_hz = 72;
	s.underruns_step = 3;
	run(&s, 72, true, true, 60000 * MS);
	CHECK(s.powers == 0);
}

static void
test_period(void)
{
	const uint32_t rates[Q1D_RATES] = {72, 60, 80, 90, 104};
	struct q1_vsync_est e;
	q1_vsync_start(&e, 72, 0);
	uint64_t count = 0;
	int64_t ts = 5000 * MS;
	unsigned seed = 7;
	double t = (double)ts;
	uint64_t made = 0;
	const uint32_t order[] = {72, 90, 104, 72, 104, 90, 80, 104, 80, 72, 80, 90, 72, 60, 72, 60, 104, 60, 90, 60, 80, 60, 72};
	for (int part = 0; part < 23; part++) {
		const double real = 13924000.0 * 72 / order[part];
		for (int i = 0; i < 2000; i++) {
			// the thread misses some, and a timestamp is off by up to 60 us; never within the change itself
			t += real;
			made++;
			seed = seed * 1664525u + 1013904223u;
			if (i > 10 && (seed >> 16) % 50 == 0) {
				continue;
			}
			ts = (int64_t)t + (int64_t)((seed >> 8) % 120000) - 60000;
			count += q1_vsync_add(&e, ts, rates);
			if (i > Q1_VSYNC_OTHER) {
				CHECK(e.hz == order[part]);
				CHECK(fabs(e.period - real) < real * 0.012);
			}
		}
		CHECK(fabs(e.period - real) < real * 0.001);
	}
	CHECK(count + 10 >= made && count <= made + 10);
	// four periods at 72 take as long as five at 90: no change of rate
	q1_vsync_start(&e, 72, 13925000);
	CHECK(e.period == 13925000);
	ts = 1000 * MS;
	q1_vsync_add(&e, ts, rates);
	for (int i = 0; i < 20; i++) {
		CHECK(q1_vsync_add(&e, ts += 4 * 13924000, rates) == 4);
	}
	CHECK(e.hz == 72);
	// nor nine at 72, that take as long as ten at 80
	for (int i = 0; i < 20; i++) {
		q1_vsync_add(&e, ts += 9 * 13924000, rates);
	}
	CHECK(e.hz == 72 && e.period < 13926000 && e.period > 13922000);
	// nor six at 72, that take as long as five at 60; nor five at 60
	for (int i = 0; i < 20; i++) {
		q1_vsync_add(&e, ts += 6 * 13924000, rates);
	}
	CHECK(e.hz == 72);
	q1_vsync_start(&e, 60, 0);
	for (int i = 0; i < 20; i++) {
		q1_vsync_add(&e, ts += 5 * 16708800ll, rates);
	}
	CHECK(e.hz == 60);
	// the last run's estimate of another rate is not taken
	q1_vsync_start(&e, 90, 13925000);
	CHECK(e.period == (double)q1d_real_period_ns(90));
	// the panels off for a minute
	ts += 60000 * MS;
	q1_vsync_start(&e, 72, 0);
	q1_vsync_add(&e, 1000 * MS, rates);
	q1_vsync_add(&e, ts, rates);
	CHECK(e.hz == 72 && e.period == (double)q1d_real_period_ns(72));
}

//! The panels at another rate from one power-up on, seen badly: every other vsync missed, or each timestamp late by up to a tenth of a period in turn.
//! Neither has a single period to 2 % in it, and the new rate was then never measured (90 to 104 Hz, 2026-12-25)
static void
test_seen_badly(void)
{
	const uint32_t rates[Q1D_RATES] = {72, 60, 80, 90, 104};
	for (int a = 0; a < 5; a++) {
		for (int b = 0; b < 5; b++) {
			for (int how = 0; how < 3; how++) {
				if (how == 0 && rates[a] == 90 && rates[b] == 60) {
					continue; // (two periods at 60 are three at 90: nothing tells them apart)
				}
				struct q1_vsync_est e;
				q1_vsync_start(&e, rates[a], 0);
				int64_t ts = 1000 * MS;
				for (int i = 0; i < 200; i++) {
					q1_vsync_add(&e, ts += q1d_real_period_ns(rates[a]), rates);
				}
				CHECK(e.hz == rates[a]);
				ts += 630 * MS; // powered down and up
				const int64_t per = q1d_real_period_ns(rates[b]);
				int n = 0;
				for (; n < 100 && e.hz != rates[b]; n++) {
					ts += how == 0 ? 2 * per : per;
					q1_vsync_add(&e, ts + (how == 1 && n % 2 ? per * 7 / 100 : 0) + (how == 2 ? per * (n * 7 % 5) / 50 : 0), rates);
				}
				CHECK(n <= 24);
				// and it stays there, seen as badly
				for (int i = 0; i < 1000; i++, n++) {
					ts += how == 0 ? 2 * per : per;
					q1_vsync_add(&e, ts + (how == 1 && n % 2 ? per * 7 / 100 : 0) + (how == 2 ? per * (n * 7 % 5) / 50 : 0), rates);
					CHECK(e.hz == rates[b]);
				}
			}
		}
	}
}

static void
test_vsync_from(void)
{
	const int64_t p = 13888889;
	CHECK(q1_vsync_from(100, p, 50) == 100 && q1_vsync_from(100, p, 100) == 100);
	CHECK(q1_vsync_from(100, p, 101) == 100 + p && q1_vsync_from(100, p, 100 + p) == 100 + p);
	CHECK(q1_vsync_from(100, p, 101 + p) == 100 + 2 * p);
	// the panels off for three days: the same vsync as one at a time, at once
	int64_t after = 3 * 86400 * (int64_t)1000000000 + 12345, walked = 100;
	while (walked < after) {
		walked += 8 * p;
	}
	CHECK(q1_vsync_from(100, 8 * p, after) == walked);
}

int
main(void)
{
	test_vsync_from();
	test_panels();
	test_change();
	test_one_choice();
	test_not_offered();
	test_auo();
	test_off();
	test_failures();
	test_lost();
	test_declared_fails();
	test_came_up_wrong();
	test_period();
	test_seen_badly();
	if (fails == 0) {
		printf("ok\n");
	}
	return fails != 0;
}
