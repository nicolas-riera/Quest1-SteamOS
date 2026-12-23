// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief The panels' refresh rate: which ones they take, which one they run at, and the way back when one fails
 * (comp_window_mdp_refresh.c; docs/direct-scanout.md "90 Hz").
 *
 * The panels start at 72 Hz. With kernel/panel-90hz.patch Samsung's panels take 90 too; AUO's do not, and the kernel then
 * says so (fb0/msm_fb_panel_info). A rate is written to fb0/dynamic_fps and taken by the display engine after the next
 * commit, without a blank. What tells whether it went well: the vsyncs' period, measured, the display engine's count of
 * underruns, and the left panel's own frame signal (its TE pin, which SyncBoss times the cameras on; the kernel keeps the
 * last one's time). None of them sees a panel that shows garbage, so 90 Hz is on trial until somebody has worn the headset at it for
 * half a minute, once and for all on that headset. The trial is a file: found at SteamVR's start, the last session ended
 * there (a hold of the power button, most likely), and SteamVR starts at 72 again (quest1-frame-settings).
 *
 * No Monado in here: test_refresh.c checks it on the PC (tests/test_native.py).
 */
#pragma once

#include "quest1_direct_proto.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

//! What the kernel says it can do (fb0/msm_fb_panel_info: "key=value" lines): Q1D_HZ_HIGH or, without it, 0
static inline uint32_t
q1_refresh_high(const char *panel_info)
{
	const char *dyn = strstr(panel_info, "dyn_fps_en="), *max = strstr(panel_info, "max_fps=");
	return dyn != NULL && atoi(dyn + 11) == 1 && max != NULL && atoi(max + 8) >= (int)Q1D_HZ_HIGH ? Q1D_HZ_HIGH : 0;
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

//! So many periods in a row of the other rate, and it is the rate now
#define Q1_VSYNC_OTHER 3

struct q1_vsync_est
{
	uint32_t hz;    //!< the rate the panels run at, as measured
	double period;  //!< ns, averaged over ~64 periods
	int64_t prev;   //!< the previous vsync
	uint32_t other; //!< periods in a row that were the other rate's
};

static inline void
q1_vsync_start(struct q1_vsync_est *e, uint32_t hz, int64_t last_period)
{
	const double real = (double)q1d_real_period_ns(hz);
	*e = (struct q1_vsync_est){.hz = hz, .period = real};
	// the last run's estimate when it is this rate's
	if (last_period > real * 0.98 && last_period < real * 1.02) {
		e->period = (double)last_period;
	}
}

//! A vsync at `ts`. Returns how many there were since the last one (the thread may have missed some: an event only keeps the
//! last timestamp).
static inline uint32_t
q1_vsync_add(struct q1_vsync_est *e, int64_t ts)
{
	const int64_t prev = e->prev;
	e->prev = ts;
	if (prev <= 0 || ts <= prev) {
		return prev <= 0 ? 1 : 0;
	}
	const double d = (double)(ts - prev);
	// One period of the other rate? Only single ones count: four at 72 are five at 90
	const uint32_t hz2 = e->hz == Q1D_HZ_HIGH ? Q1D_HZ_BASE : Q1D_HZ_HIGH;
	const double p2 = (double)q1d_real_period_ns(hz2);
	if (d > p2 * 0.98 && d < p2 * 1.02) {
		if (++e->other >= Q1_VSYNC_OTHER) {
			q1_vsync_start(e, hz2, (int64_t)d);
			e->prev = ts;
		}
		return 1;
	}
	const uint32_t k = (uint32_t)(d / e->period + 0.5);
	if (k >= 1 && k <= 4 && d / k > e->period * 0.98 && d / k < e->period * 1.02) {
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

//! The kernel takes the rate after the next commit: the measured one must be there by then
#define Q1_REFRESH_SETTLE_NS 1500000000ll
//! Underruns are looked at from here on (the change itself may cost one)
#define Q1_REFRESH_GRACE_NS 300000000ll
//! So many within Q1_REFRESH_UNDERRUN_NS, and the display engine cannot feed the panels at that rate
#define Q1_REFRESH_UNDERRUNS 8
#define Q1_REFRESH_UNDERRUN_NS 10000000000ll
//! A panel that has given no frame signal for that long no longer runs
#define Q1_REFRESH_TE_NS 500000000ll
//! Worn that long at a rate, it is one the wearer can see something at
#define Q1_REFRESH_TRUST_NS 30000000000ll

struct q1_refresh
{
	uint32_t high;      //!< the other rate the panels take, 0: none
	uint32_t asked;     //!< the rate last written to the kernel
	int64_t asked_ns;   //!< when; the time with the panels off does not count
	int64_t last_ns;    //!< the last call
	int64_t on_ns;      //!< when the panels were lit, 0: they are not
	int64_t worn_ns;    //!< worn at `high`, in all
	int64_t underruns;  //!< the count at underruns_ns, -1: not taken yet
	int64_t underruns_ns;
	bool te;            //!< the panel's frame signal was seen at 72 Hz: its absence means something
	bool settled;       //!< the panels were measured at `asked`
	bool trusted;       //!< `high` has been worn for Q1_REFRESH_TRUST_NS, on this headset
	bool failed;        //!< `high` did not hold: not again until Monado starts anew
};

enum q1_refresh_do
{
	Q1_REFRESH_NOTHING = 0,
	Q1_REFRESH_WRITE = 1, //!< write `asked` to the kernel
	Q1_REFRESH_TRIED = 2, //!< first make the file that says `high` is on trial (with Q1_REFRESH_WRITE)
	Q1_REFRESH_TRUST = 4, //!< remove that file, and remember that `high` is good
	Q1_REFRESH_FAIL = 8,  //!< `high` does not hold: the panels go back to 72 (with Q1_REFRESH_WRITE)
};

static inline void
q1_refresh_start(struct q1_refresh *r, uint32_t high, uint32_t now_hz, bool trusted)
{
	*r = (struct q1_refresh){.high = high, .asked = now_hz, .underruns = -1, .settled = true, .trusted = trusted};
}

/*!
 * Called ~10 times a second. `want`: the rate asked for (0: none), `measured`: the one the vsyncs show, `on`: the panels
 * are lit (nothing is written otherwise: the kernel would forget it, and there is no vsync to measure), `worn`: somebody
 * looks at them, `underruns`: the display engine's count (-1: unknown), `te`: the time of the panel's last frame signal (0:
 * unknown). Returns what to do (enum q1_refresh_do).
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
	if (!on) {
		r->asked_ns += dt;
		r->on_ns = 0;
		r->underruns = -1;
		return Q1_REFRESH_NOTHING;
	}
	if (r->on_ns == 0) {
		r->on_ns = now;
	}
	if (want != Q1D_HZ_BASE && (r->high == 0 || want != r->high || r->failed)) {
		want = want == 0 && !r->failed ? r->asked : Q1D_HZ_BASE;
	}
	if (want != r->asked) {
		r->asked = want;
		r->asked_ns = now;
		r->settled = false;
		r->underruns = -1;
		return Q1_REFRESH_WRITE | (want == r->high && !r->trusted ? Q1_REFRESH_TRIED : 0);
	}
	const int64_t since = now - r->asked_ns, lit = now - r->on_ns;
	bool bad = false;
	if (r->asked == Q1D_HZ_BASE && since > Q1_REFRESH_SETTLE_NS) {
		r->te = te > 0 && now - te < Q1_REFRESH_TE_NS / 5;
	}
	if (measured == r->asked) {
		r->settled = true;
	} else if (since > Q1_REFRESH_SETTLE_NS) {
		if (r->settled || r->asked == Q1D_HZ_BASE) {
			// it was there and something took it away, or the way back did not take: once more
			r->asked_ns = now;
			r->settled = false;
			r->underruns = -1;
			return Q1_REFRESH_WRITE;
		}
		bad = true;
	}
	if (r->asked == Q1D_HZ_BASE) {
		return Q1_REFRESH_NOTHING;
	}
	if (since > Q1_REFRESH_GRACE_NS && lit > Q1_REFRESH_GRACE_NS && underruns >= 0) {
		if (r->underruns >= 0 && underruns - r->underruns >= Q1_REFRESH_UNDERRUNS) {
			bad = true;
		}
		if (r->underruns < 0 || now - r->underruns_ns > Q1_REFRESH_UNDERRUN_NS) {
			r->underruns = underruns;
			r->underruns_ns = now;
		}
	}
	if (r->te && since > Q1_REFRESH_TE_NS && lit > Q1_REFRESH_TE_NS && now - te > Q1_REFRESH_TE_NS) {
		bad = true;
	}
	if (bad) {
		r->failed = true;
		r->trusted = false;
		r->asked = Q1D_HZ_BASE;
		r->asked_ns = now;
		r->settled = false;
		return Q1_REFRESH_WRITE | Q1_REFRESH_FAIL;
	}
	if (worn && r->settled && !r->trusted && (r->worn_ns += dt) >= Q1_REFRESH_TRUST_NS) {
		r->trusted = true;
		return Q1_REFRESH_TRUST;
	}
	return Q1_REFRESH_NOTHING;
}
