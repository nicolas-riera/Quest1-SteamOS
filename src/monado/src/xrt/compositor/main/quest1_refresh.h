// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief The panels' refresh rate: which ones they take, which one they run at, and the way back when one fails
 * (comp_window_mdp_refresh.c; docs/direct-scanout.md "90 Hz", "104 Hz", "60 Hz").
 *
 * The panels start at 72 Hz. Samsung's take 60 as Meta made them, and 80, 90 and 104 with kernel/panel-90hz.patch and
 * panel-104hz.patch; AUO's take 60 with panel-60hz.patch. The kernel says which (fb0/msm_fb_panel_info). 60 to 90 share a
 * DSI clock: the rate is written to
 * fb0/dynamic_fps and taken by the display engine after the next commit, without a blank. 104 is on a faster clock, its
 * "link", which the panels take only as they are powered up: fb0/power_on_fps, then off and on, half a second of black.
 *
 * What tells whether a rate went well: the vsyncs' period, measured, the display engine's count of underruns, and the left
 * panel's own frame signal (its TE pin, which SyncBoss times the cameras on; the kernel keeps the last one's time). None of
 * them sees a panel that shows garbage, so each rate is on trial until somebody has worn the headset at it for half a
 * minute, once and for all on that headset; but for the one that the panels' maker and Meta declared (q1_refresh_declared). The underruns are looked at in 72 too: panels that came up wrong are powered down and up
 * again (Q1_REFRESH_RESET). The trial is a file: found at SteamVR's start, the last session ended there (a
 * hold of the power button, most likely), and SteamVR starts at 72 again (quest1-frame-settings).
 *
 * No Monado in here: test_refresh.c checks it on the PC (tests/test_native.py).
 */
#pragma once

#include "quest1_direct_proto.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static inline uint32_t
q1_refresh_info(const char *panel_info, const char *key)
{
	const size_t n = strlen(key);
	for (const char *p = panel_info; p != NULL && *p != 0; p = strchr(p, '\n'), p = p != NULL ? p + 1 : NULL) {
		if (strncmp(p, key, n) == 0 && p[n] == '=') {
			return (uint32_t)strtoul(p + n + 1, NULL, 10);
		}
	}
	return 0;
}

//! What the kernel says it can do (fb0/msm_fb_panel_info: "key=value" lines). `link`: the rates' links (0 the one the panels
//! start with, 1 the faster). Returns how many rates, 72 the first, then the others upwards.
static inline uint32_t
q1_refresh_rates(const char *panel_info, uint32_t rates[Q1D_RATES], uint32_t link[Q1D_RATES])
{
	uint32_t n = 0;
	memset(rates, 0, sizeof(rates[0]) * Q1D_RATES);
	memset(link, 0, sizeof(link[0]) * Q1D_RATES);
	rates[n++] = Q1D_HZ_BASE;
	if (q1_refresh_info(panel_info, "dyn_fps_en") != 1) {
		return n;
	}
	const uint32_t least = q1_refresh_info(panel_info, "min_fps");
	if (least != 0 && least <= 60) {
		rates[n++] = 60;
	}
	for (uint32_t hz = 80; hz <= 90 && hz <= q1_refresh_info(panel_info, "max_fps"); hz += 10) {
		rates[n++] = hz;
	}
	if (q1_refresh_info(panel_info, "power_on_fps") == 104) {
		link[n] = 1;
		rates[n++] = 104;
	}
	return n;
}

//! Is this rate, besides 72, one of Meta's own for these panels? 60 on Samsung's: its device tree has declared 60 to 72 Hz for them
//! since the source release and in the last update's boot image, by the same front porch, and none for AUO's (2026-12-24).
static inline bool
q1_refresh_declared(const char *panel_info, uint32_t hz)
{
	return hz == 60 && strstr(panel_info, "panel_name=Dual Samsung ") != NULL;
}

//! Both panels' underruns so far, from the display engine's "stat" file ("... underrun: 00000003"). -1: not there
static inline int64_t
q1_refresh_underruns(const char *stat)
{
	int64_t sum = -1;
	for (const char *p = stat; (p = strstr(p, "underrun: ")) != NULL;) {
		p += 10;
		sum = (sum < 0 ? 0 : sum) + strtol(p, NULL, 10);
	}
	return sum;
}

/*
 * The vsyncs' period.
 */

//! So many periods in a row of another rate, and it is the rate now
#define Q1_VSYNC_OTHER 3
//! ... or so many vsyncs that lie on another rate's grid and not on this one's. One period at a time has to be right to 2 %: at 90 to 104 Hz as a
//! stream started the panels showed 10 to 11 pictures in each 0.1 s for 1.6 s, "104" was never measured, and Monado took them for panels that had
//! come up wrong: down and up again, a second dark moment for nothing (2026-12-25)
#define Q1_VSYNC_SEEN 9

struct q1_vsync_est
{
	uint32_t hz;       //!< the rate the panels run at, as measured
	double period;     //!< ns, averaged over ~64 periods
	int64_t prev;      //!< the previous vsync
	uint32_t other;    //!< periods in a row that were another rate's,
	uint32_t other_hz; //!< ... this one's
	int64_t seen[Q1_VSYNC_SEEN]; //!< the last vsyncs, the newest first
	uint32_t seen_n;
};

static inline bool
q1_vsync_near(double d, double period)
{
	return d > period * 0.98 && d < period * 1.02;
}

//! Whether the vsyncs seen are the panels' at that `period`: each a whole number of periods after the one before, to an eighth of one (a timestamp is taken by
//! an interrupt, which a busy CPU has late), and all of them together to 1 %.
static inline bool
q1_vsync_fits(const struct q1_vsync_est *e, double period)
{
	double periods = 0;
	for (uint32_t i = 0; i + 1 < Q1_VSYNC_SEEN; i++) {
		const double d = (double)(e->seen[i] - e->seen[i + 1]);
		const double k = (double)(int64_t)(d / period + 0.5);
		if (k < 1 || d - k * period > period / 8 || k * period - d > period / 8) {
			return false;
		}
		periods += k;
	}
	const double all = (double)(e->seen[0] - e->seen[Q1_VSYNC_SEEN - 1]) / periods;
	return all > period * 0.99 && all < period * 1.01;
}

static inline void
q1_vsync_start(struct q1_vsync_est *e, uint32_t hz, int64_t last_period)
{
	const double real = (double)q1d_real_period_ns(hz);
	*e = (struct q1_vsync_est){.hz = hz, .period = real};
	// the last run's estimate when it is this rate's
	if (q1_vsync_near((double)last_period, real)) {
		e->period = (double)last_period;
	}
}

//! A vsync at `ts`. `rates`: those the panels can run at. Returns how many vsyncs there were since the last one (the thread may
//! have missed some: an event only keeps the last timestamp).
static inline uint32_t
q1_vsync_add(struct q1_vsync_est *e, int64_t ts, const uint32_t rates[Q1D_RATES])
{
	const int64_t prev = e->prev;
	e->prev = ts;
	if (prev <= 0 || ts <= prev) {
		return prev <= 0 ? 1 : 0;
	}
	const double d = (double)(ts - prev);
	if (d > 4.5 * e->period) { // (they were off, or powered down and up: another rate may begin here)
		e->seen_n = 0;
	}
	memmove(e->seen + 1, e->seen, sizeof(e->seen) - sizeof(e->seen[0]));
	e->seen[0] = ts;
	e->seen_n += e->seen_n < Q1_VSYNC_SEEN;
	if (e->seen_n == Q1_VSYNC_SEEN && !q1_vsync_fits(e, e->period)) {
		for (int i = 0; i < Q1D_RATES && rates[i] != 0; i++) {
			const double period = (double)q1d_real_period_ns(rates[i]);
			if (rates[i] != e->hz && q1_vsync_fits(e, period)) {
				q1_vsync_start(e, rates[i], 0);
				e->prev = ts;
				return (uint32_t)(d / period + 0.5);
			}
		}
	}
	// One period of another rate? Only single ones count: four at 72 are five at 90, nine are ten at 80, six are five at 60
	for (int i = 0; i < Q1D_RATES && rates[i] != 0; i++) {
		if (rates[i] == e->hz || !q1_vsync_near(d, (double)q1d_real_period_ns(rates[i]))) {
			continue;
		}
		e->other = rates[i] == e->other_hz ? e->other + 1 : 1;
		e->other_hz = rates[i];
		if (e->other >= Q1_VSYNC_OTHER) {
			q1_vsync_start(e, rates[i], (int64_t)d);
			e->prev = ts;
		}
		return 1;
	}
	const uint32_t k = (uint32_t)(d / e->period + 0.5);
	if (k >= 1 && k <= 4 && q1_vsync_near(d / k, e->period)) {
		e->period += (d / k - e->period) / 64.0;
		if (k == 1) {
			e->other = 0;
		}
	}
	return k >= 1 ? k : 1;
}

/*
 * The change of rate.
 */

//! The kernel takes a rate after the next commit, or as the panels are powered up: the measured one must be there by then
#define Q1_REFRESH_SETTLE_NS 1500000000ll
//! Not before the panels have been lit that long: the display engine drops a rate written while it still comes up, and says nothing of it. 90
//! was asked for as the headset was put on for the first time, "did not hold", and was off the offer until Monado started anew (worn, 2026-12-25).
//! Half a second until that evening; a write lost all the same is made again (below), and 104 to 90 has that much less of 72 on its way
#define Q1_REFRESH_LIT_NS 200000000ll
//! A rate is asked of the panels once nobody has asked for another for that long: somebody going through the list gets the one they stop at. In ten
//! minutes of use a list was gone through from 104 to 60 and back to 90, each step a change (worn, 2026-12-25).
#define Q1_REFRESH_STILL_NS 400000000ll
//! ... and that long where it takes a power-up, the only change that anybody sees
#define Q1_REFRESH_STILL_POWER_NS 1500000000ll
//! A rate the panels take live and never ran at, with nothing wrong about them: the write was lost. So often again before the rate is blamed
#define Q1_REFRESH_LOST 3
//! Underruns are looked at from here on (the change itself may cost one)
#define Q1_REFRESH_GRACE_NS 300000000ll
//! So many within Q1_REFRESH_UNDERRUN_NS, and the display engine cannot feed the panels at that rate
#define Q1_REFRESH_UNDERRUNS 8
#define Q1_REFRESH_UNDERRUN_NS 10000000000ll
//! ... spread over so many calls (10 a second): a burst that is over says nothing. 104 Hz came up while a stream started, had some within a tenth of
//! a second, and got a second power-up for it (worn, 2026-12-25); a display engine that starves has them in every one
#define Q1_REFRESH_BURSTS 4
//! The display engine starved for good, whatever the rate: so many within Q1_REFRESH_FLOOD_NS. The panels come up like that now and then:
//! 104 to 72, worn, 2026-12-23: the right one in coloured lines, 357 underruns in less than 0.5 s, right again after the next power-up.
#define Q1_REFRESH_FLOOD 30
#define Q1_REFRESH_FLOOD_NS 500000000ll
//! Then they are powered down and up again, half a second of black: so many times at most in Q1_REFRESH_RESET_NS
#define Q1_REFRESH_RESETS 3
#define Q1_REFRESH_RESET_NS 60000000000ll
//! A rate nobody has worn yet gets one such try: the next time it is the rate's fault
#define Q1_REFRESH_RESETS_NEW 1
//! A power-up to the faster link that brings no vsync at all says nothing of the rate: about every other one does that when they follow each
//! other within a second (2026-12-25). So many more in a row, new rate or not,
#define Q1_REFRESH_MISSES 3
//! ... then 72 for that long, the rate still on offer; and after so many such rests without one vsync at it, it is the rate after all. Until then
//! 104 was gone from SteamVR's list until Monado started anew, and a stream went on at 90
#define Q1_REFRESH_REST_NS 20000000000ll
#define Q1_REFRESH_RESTS 3
//! A panel that has given no frame signal for that long no longer runs
#define Q1_REFRESH_TE_NS 500000000ll
//! Worn that long at a rate, it is one the wearer can see something at
#define Q1_REFRESH_TRUST_NS 30000000000ll

struct q1_refresh
{
	uint32_t rates[Q1D_RATES]; //!< the rates the panels take, 72 first
	uint32_t link[Q1D_RATES];  //!< their links
	uint32_t n;
	uint32_t trusted; //!< bits: worn for Q1_REFRESH_TRUST_NS, on this headset
	uint32_t failed;  //!< bits: did not hold, not again until Monado starts anew
	uint32_t now;     //!< the rate last written to the kernel (an index)
	int64_t asked_ns; //!< when; the time with the panels off does not count
	int64_t last_ns;  //!< the last call
	int64_t on_ns;    //!< when the panels were lit, 0: they are not
	int64_t worn_ns[Q1D_RATES]; //!< worn at each, in all
	int64_t underruns;          //!< the count at underruns_ns, -1: not taken yet
	int64_t underruns_ns;
	int64_t underruns_last; //!< the count at the last call,
	uint32_t bursts;        //!< ... and how many calls since underruns_ns saw it go up
	uint32_t want;          //!< asked for,
	int64_t want_ns;        //!< ... since then
	uint32_t again; //!< how often `now` had to be written again
	uint32_t lost;  //!< ... because the panels never ran at it
	uint32_t resets;  //!< how often the panels were powered down and up for underruns
	int64_t reset_ns; //!< the first of those times
	uint32_t misses;  //!< power-ups in a row that brought no vsync at `now`
	uint32_t rests;   //!< how often `resting` was left alone for a while because of them,
	uint32_t resting; //!< ... this rate (0: none)
	int64_t rest_ns;  //!< ... the last time
	bool te;      //!< the panel's frame signal was seen at 72 Hz: its absence means something
	bool settled; //!< the panels were measured at `now`
};

enum q1_refresh_do
{
	Q1_REFRESH_NOTHING = 0,
	Q1_REFRESH_WRITE = 1,  //!< write the rate `now` to dynamic_fps
	Q1_REFRESH_POWER = 2,  //!< write it to power_on_fps instead, and power the panels down and up
	Q1_REFRESH_TRIAL = 4,  //!< first make the file that says it is on trial
	Q1_REFRESH_TRUST = 8,  //!< remove that file, and remember that the rate is good
	Q1_REFRESH_FAIL = 16,  //!< the rate they were at does not hold (`failed`): the panels go back to 72
	Q1_REFRESH_RESET = 32, //!< with Q1_REFRESH_POWER: they came up wrong, the rate is not blamed
	Q1_REFRESH_REST = 64,  //!< they came up wrong time after time: 72 for a while, and the rate stays on offer
};

static inline uint32_t
q1_refresh_hz(const struct q1_refresh *r)
{
	return r->rates[r->now];
}

static inline int
q1_refresh_index(const struct q1_refresh *r, uint32_t hz)
{
	for (uint32_t i = 0; i < r->n; i++) {
		if (r->rates[i] == hz) {
			return (int)i;
		}
	}
	return -1;
}

//! `trusted`: bits of the rates known to be good on this headset, besides the declared ones
static inline void
q1_refresh_start(struct q1_refresh *r, const char *panel_info, uint32_t now_hz, uint32_t trusted)
{
	*r = (struct q1_refresh){.trusted = trusted, .underruns = -1, .settled = true};
	r->n = q1_refresh_rates(panel_info, r->rates, r->link);
	for (uint32_t k = 1; k < r->n; k++) {
		r->trusted |= q1_refresh_declared(panel_info, r->rates[k]) ? 1u << k : 0;
	}
	const int i = q1_refresh_index(r, now_hz);
	r->now = i > 0 ? (uint32_t)i : 0;
}

//! Goes towards the rate `to`: the next write, one link's rate at a time (90 is reached from 104 by 72's power-up).
static inline int
q1_refresh_go(struct q1_refresh *r, int64_t now, uint32_t to)
{
	const bool power = r->link[to] != r->link[r->now];
	r->now = power && r->link[to] == 0 ? 0 : to;
	r->asked_ns = now;
	r->settled = false;
	r->underruns = -1;
	r->again = 0;
	r->lost = 0;
	return (power ? Q1_REFRESH_POWER : Q1_REFRESH_WRITE) |
	       (r->now != 0 && (r->trusted & 1u << r->now) == 0 ? Q1_REFRESH_TRIAL : 0);
}

//! The panels down and up again at the rate they are at (from 90 at 72: 90 is live, and asked for again after it), if that was
//! not done too often of late. 0: it was.
static inline int
q1_refresh_reset(struct q1_refresh *r, int64_t now)
{
	if (r->resets == 0 || now - r->reset_ns > Q1_REFRESH_RESET_NS) {
		r->resets = 0;
		r->reset_ns = now;
	}
	if (r->resets >= Q1_REFRESH_RESETS) {
		return Q1_REFRESH_NOTHING;
	}
	r->resets++;
	if (r->link[r->now] == 0) {
		r->now = 0;
	}
	r->asked_ns = now;
	r->settled = false;
	r->underruns = -1;
	return Q1_REFRESH_POWER | Q1_REFRESH_RESET;
}

//! The display engine's count is `underruns` now. `least`: so many make it one that starves, if they keep coming
static inline bool
q1_refresh_starves(struct q1_refresh *r, int64_t underruns, int64_t least)
{
	if (r->underruns >= 0 && underruns > r->underruns_last) {
		r->bursts++;
	}
	r->underruns_last = underruns;
	return r->underruns >= 0 && underruns - r->underruns >= least && r->bursts >= Q1_REFRESH_BURSTS;
}

//! Counted from here on
static inline void
q1_refresh_count(struct q1_refresh *r, int64_t underruns, int64_t now)
{
	r->underruns = underruns;
	r->underruns_ns = now;
	r->bursts = 0;
}

/*!
 * Called ~10 times a second. `want`: the rate asked for (0: none), `measured`: the one the vsyncs show, `on`: the panels
 * are lit (else there is no vsync to measure, and nothing is written but what the next power-up is to bring), `worn`: somebody looks at them, `underruns`: the
 * display engine's count (-1: unknown), `te`: the time of the panel's last frame signal (0: unknown). Returns what to do
 * (enum q1_refresh_do).
 */
static inline int
q1_refresh_step(struct q1_refresh *r,
                int64_t now,
                uint32_t want,
                uint32_t measured,
                bool on,
                bool worn,
                int64_t underruns,
                int64_t te)
{
	const int64_t dt = r->last_ns > 0 ? now - r->last_ns : 0;
	r->last_ns = now;
	if (want != r->want) {
		r->want = want;
		r->want_ns = now;
	}
	// nobody says: the rate stays; one the panels do not take, or that did not hold: 72
	const int asked = q1_refresh_index(r, want);
	uint32_t to = want == 0 ? r->now : asked < 0 || (r->failed & 1u << asked) != 0 ? 0 : (uint32_t)asked;
	if (to != 0 && to == r->resting && now - r->rest_ns < Q1_REFRESH_REST_NS) {
		to = 0;
	}
	const bool power = r->link[to] != r->link[r->now];
	const bool still = now - r->want_ns >= (power ? Q1_REFRESH_STILL_POWER_NS : Q1_REFRESH_STILL_NS);
	if (!on) {
		r->asked_ns += dt;
		r->on_ns = 0;
		r->underruns = -1;
		// chosen while nobody wears the headset, or a stream's rate and the stream is over: the panels come up on the right link, not on the
		// other one to go dark once more in front of the eyes (worn, 2026-12-25). Not a rate that is new here: somebody is to see that one come
		return power && still && (to == 0 || (r->trusted & 1u << to) != 0) ? q1_refresh_go(r, now, to) : Q1_REFRESH_NOTHING;
	}
	if (r->on_ns == 0) {
		r->on_ns = now;
	}
	const int64_t since = now - r->asked_ns, lit = now - r->on_ns;
	if (measured == q1_refresh_hz(r)) {
		r->settled = true;
		if (r->link[r->now] != 0 && since > Q1_REFRESH_SETTLE_NS) {
			r->misses = r->rests = r->resting = 0;
		}
	}
	// `wrong`: the panels show nothing of the rate they were powered up at. That is the power-up more often than the rate: at
	// 90 to 104 Hz under a stream the DSI link came up with its FIFOs in error, and 104 was off the offer until Monado
	// started anew (2026-12-24)
	bool bad = false, wrong = false;
	if (!r->settled || measured != q1_refresh_hz(r)) {
		if (since > Q1_REFRESH_SETTLE_NS && lit > Q1_REFRESH_SETTLE_NS) {
			if (r->settled || r->now == 0) {
				// it was there and something took it away, or the way back did not take: once more; 72 the one way and
				// then the other (it is refused live on the faster link, and a power-up changes nothing within a link)
				const bool cycle = r->link[r->now] != 0 || (r->now == 0 && (r->again++ & 1) != 0);
				r->asked_ns = now;
				r->settled = false;
				r->underruns = -1;
				return r->n < 2 ? Q1_REFRESH_NOTHING : cycle ? Q1_REFRESH_POWER : Q1_REFRESH_WRITE;
			}
			wrong = true;
		}
	}
	if (r->now == 0) {
		if (since > Q1_REFRESH_SETTLE_NS) {
			r->te = te > 0 && now - te < Q1_REFRESH_TE_NS / 5;
		}
		if (since > Q1_REFRESH_GRACE_NS && lit > Q1_REFRESH_GRACE_NS && underruns >= 0) {
			if (q1_refresh_starves(r, underruns, Q1_REFRESH_FLOOD)) {
				const int todo = q1_refresh_reset(r, now);
				if (todo != Q1_REFRESH_NOTHING) {
					return todo;
				}
			}
			if (r->underruns < 0 || now - r->underruns_ns >= Q1_REFRESH_FLOOD_NS) {
				q1_refresh_count(r, underruns, now);
			}
		}
	} else {
		if (since > Q1_REFRESH_GRACE_NS && lit > Q1_REFRESH_GRACE_NS && underruns >= 0) {
			if (q1_refresh_starves(r, underruns, Q1_REFRESH_UNDERRUNS)) {
				// a rate this headset was worn at: the panels may have come up wrong, that first
				const int todo = (r->trusted & 1u << r->now) != 0 ? q1_refresh_reset(r, now) : Q1_REFRESH_NOTHING;
				if (todo != Q1_REFRESH_NOTHING) {
					return todo;
				}
				bad = true;
			}
			if (r->underruns < 0 || now - r->underruns_ns > Q1_REFRESH_UNDERRUN_NS) {
				q1_refresh_count(r, underruns, now);
			}
		}
		if (r->te && since > Q1_REFRESH_TE_NS && lit > Q1_REFRESH_TE_NS && now - te > Q1_REFRESH_TE_NS) {
			wrong = true;
		}
	}
	// (they ran on at the rate before, so nothing is known of this one)
	if (wrong && !bad && !r->settled && r->link[r->now] == 0 && measured != q1_refresh_hz(r) && !(r->te && now - te > Q1_REFRESH_TE_NS) &&
	    r->lost < Q1_REFRESH_LOST) {
		r->lost++;
		r->asked_ns = now;
		r->underruns = -1;
		return Q1_REFRESH_WRITE;
	}
	if (wrong && !bad && !r->settled && r->link[r->now] != 0) {
		if (r->misses < Q1_REFRESH_MISSES) {
			r->misses++;
			r->asked_ns = now;
			r->underruns = -1;
			return Q1_REFRESH_POWER | Q1_REFRESH_RESET;
		}
		r->misses = 0;
		if (r->rests < Q1_REFRESH_RESTS) {
			r->rests++;
			r->resting = r->now;
			r->rest_ns = now;
			return q1_refresh_go(r, now, 0) | Q1_REFRESH_REST;
		}
	}
	if (wrong) {
		const bool trusted = (r->trusted & 1u << r->now) != 0;
		const bool more = trusted || r->resets < Q1_REFRESH_RESETS_NEW || now - r->reset_ns > Q1_REFRESH_RESET_NS;
		const int todo = r->link[r->now] != 0 && more ? q1_refresh_reset(r, now) : Q1_REFRESH_NOTHING;
		if (todo != Q1_REFRESH_NOTHING) {
			return todo;
		}
		bad = true;
	}
	if (bad) {
		r->failed |= 1u << r->now;
		r->trusted &= ~(1u << r->now);
		return q1_refresh_go(r, now, 0) | Q1_REFRESH_FAIL;
	}
	if (to != r->now && still && lit >= Q1_REFRESH_LIT_NS && (r->settled || since > Q1_REFRESH_SETTLE_NS)) {
		return q1_refresh_go(r, now, to);
	}
	if (r->now != 0 && worn && r->settled && (r->trusted & 1u << r->now) == 0 &&
	    (r->worn_ns[r->now] += dt) >= Q1_REFRESH_TRUST_NS) {
		r->trusted |= 1u << r->now;
		return Q1_REFRESH_TRUST;
	}
	return Q1_REFRESH_NOTHING;
}

//! The first of vsync, vsync + period... that is not before `after`. Counted, not walked: with the panels off their last vsync stays where
//! it was, and after three days nobody wore the headset each frame walked two million of them (2026-12-24, by reading).
static inline int64_t
q1_vsync_from(int64_t vsync, int64_t period, int64_t after)
{
	return vsync >= after ? vsync : vsync + (after - vsync + period - 1) / period * period;
}
