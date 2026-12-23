// wmr_vtouch.h: a WMR controller in use given to Meta's tracking as a Touch controller of our own (q1vtouch_model.h, q1vtouch_shm.h,
// docs/wmr-controllers.md "Meta's prediction for a lost WMR controller"): the LEDs drawn for Meta's tracker where ours has
// the controller, and Meta's pose of it taken back when ours loses it.
//
// The user (2026-12-20): a lost WMR controller must be carried on by Meta's own tracking, as a Touch controller is ("make
// it pass for a Touch and use its prediction"), not by a model of ours. So while our tracker sees the controller, the
// made-up Touch controller's model (its calibration's LEDs) is drawn on the WMR controller's body frame into the CONTROLLER frames
// Meta's tracker gets, its IMU given as that controller's (q1wmrhal); Meta's tracker follows a Touch controller
// there. When ours loses it, nothing is drawn, and Meta's tracker goes on as for a Touch controller out of the cameras'
// sight: that pose is the one SteamVR gets.
//
// Pure logic: test_wmr_vtouch.cpp.
#pragma once

#include "../q1wmr/q1vtouch_shm.h"
#include "wmr_optical.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace q1vt {

using q1opt::Led;
using q1opt::M3;
using q1opt::Pose;
using q1opt::V3;

//! The spots of the model's LEDs at P (the body, world frame) in each view (camera index: View's order), as bright as a
//! LED of that distance shows at the WMR exposure: count per camera, at most Q1VTOUCH_BLOBS
inline void Draw(const Pose &P, const std::vector<Led> &leds, const std::vector<q1opt::View> &views, const int camIndex[],
                 double facing, q1vtouch_set &out)
{
	for (size_t vi = 0; vi < views.size(); vi++) {
		const q1opt::View &v = views[vi];
		const int c = camIndex[vi];
		if (c < 0 || c >= Q1VTOUCH_CAMS || !v.cam)
			continue;
		for (const Led &l : leds) {
			V3 x, dir;
			if (q1opt::Seen(P, l, v.centre, x, dir) < facing)
				continue;
			double px, py;
			if (!v.cam->Project(v.worldFromCam.T() * dir, px, py) || px < 2 || py < 2 || px > 637 || py > 477)
				continue;
			if (out.count[c] >= Q1VTOUCH_BLOBS)
				break;
			const double d = std::max(0.1, (x - v.centre).Norm());
			// a LED 1 m away gives ~150 DN at 400 us (the WMR ones at brightness 100: wmr_leds.h); clipped as the camera does
			q1vtouch_blob &b = out.blob[c][out.count[c]++];
			b.x = (float)px, b.y = (float)py, b.peak = (float)std::min(230.0, std::max(60.0, 150 / (d * d)));
			b.sigma = (float)std::max(0.9, 0.28 / d);
		}
	}
}

//! Meta's pose of the stand-in against the body pose it was drawn at: Meta's tracker gives the pose of some frame of its
//! model (its origin, or its IMU), fixed to the drawn one. Learnt while both are known (X = P_drawn^-1 P_meta, smoothed),
//! used to take Meta's place for it back to the WMR controller's body when ours has none. Its place only: the turn stays
//! the IMU's (the same samples Meta's tracker is given), from our last fix on. Until 2026-12-23 it was Meta's turn through
//! the learnt one: drawn with the wrong model (wmr_touchleds.h, HandId), the stand-in was taken the wrong way round, the
//! learnt turn was 177 degrees (4 to 13 in truth) and out of sight the controller pointed backwards.
class Link
{
public:
	//! both at one time: ours sure, Meta's tracked
	void Learn(const Pose &drawn, const Pose &meta)
	{
		const M3 r = drawn.R.T() * meta.R;
		const V3 t = drawn.R.T() * (meta.p - drawn.p);
		if (t.Norm() > 0.15)
			return; // Meta's tracker is on something else: not its offset
		if (n == 0) {
			R = r, T = t;
		} else {
			const double a = n < 30 ? 1.0 / (n + 1) : 1.0 / 30;
			R = q1opt::Exp(q1opt::Log(r * R.T()) * a) * R;
			T = T + (t - T) * a;
		}
		n++;
		spread = std::max(spread, (t - T).Norm());
	}
	bool Known() const { return n >= 10; }
	//! the body's place from Meta's pose, the body turned as our IMU has it
	V3 Place(const Pose &meta, const M3 &body) const { return meta.p - body * T; }
	//! how far Meta's pose is from ours now, through the link (m): how well it follows the drawn LEDs
	double Off(const Pose &drawn, const Pose &meta) const { return Known() ? (Place(meta, drawn.R) - drawn.p).Norm() : -1; }
	void Reset() { n = 0, spread = 0, R = M3(), T = V3(); }
	double TranslationM() const { return T.Norm(); }
	double RotationDeg() const { return q1opt::Log(R).Norm() * 180 / M_PI; }
	int Samples() const { return n; }

private:
	M3 R; //!< for the log only
	V3 T;
	int n = 0;
	double spread = 0;
};

//! Where the controller is shown as its source changes: ours (followed), Meta's (out of sight, carried on by Meta's
//! tracker) or held. At a change the shown place is kept: the difference between the old source and the new one is
//! added to the new one. Meta's prediction keeps it all the time it carries the controller, so the controller stays where
//! ours lost it and moves only as Meta's tracker moves it. Held, it stays where it is shown, wherever Meta's prediction
//! had taken it: until 2026-12-23 it faded back to where ours had it last, 26 to 36 cm away in the log of that evening.
//! Found again, it fades to ours in kFadeS. Until 2026-12-21 it
//! faded at every change, and in 60 ms the controller went to Meta's own place for it, wherever Meta's tracker had it:
//! worn that day, it went in and out of sight and "teleports to a random place each time it loses the tracking; it must
//! stay where it lost it" (user). In 10 s of that, Meta's tracker had seen the controller in 55 of its 781 poses.
class Shown
{
public:
	enum Source { kOurs = 0, kMeta = 1, kHeld = 2 };
	//! Which source has it. sure: our tracker is; meta: Meta's has a pose for it; asleep: at rest, its LEDs off (q1wmrd);
	//! still: no motion for 0.3 s. A controller that lies still is where it is: put down, its firmware turns the LEDs off
	//! before a second is over and q1wmrd says asleep a second after that; Meta's tracker moved it in between (worn,
	//! 2026-12-23: "it teleports lower as it goes to sleep"; with still at 1 s, again, in the 0.45 s left).
	int Of(bool sure, bool meta, bool asleep, bool still) const
	{
		if (asleep && ever)
			return kHeld;
		return sure ? kOurs : meta && !still ? kMeta : kHeld;
	}
	//! from: where the source has it now (held, before it was ever shown: where to); returns where it is shown
	V3 Step(int source, const V3 &from, double now)
	{
		if (ever && source == kHeld) {
			by = source, last = now;
			return at;
		}
		if (ever && source != by)
			jump = at - from;
		if (source != kMeta)
			jump = jump * (last > 0 ? exp(-std::min(1.0, now - last) / kFadeS) : 0);
		by = source, ever = true, last = now;
		at = from + jump;
		return at;
	}
	void Reset() { *this = Shown(); }
	bool Ever() const { return ever; }
	int By() const { return by; }
	const V3 &At() const { return at; }

private:
	static constexpr double kFadeS = 0.06;
	V3 at, jump;
	double last = 0;
	int by = -1;
	bool ever = false;
};

//! The coming captures of the CONTROLLER frame sets, from the last ones' times
class Captures
{
public:
	void Seen(int64_t t)
	{
		if (last && t > last) {
			const int64_t d = t - last, k = (d + period / 2) / period;
			if (k >= 1 && k <= 4)
				period += (d / k - period) / 8;
			period = std::max<int64_t>(20000000, std::min<int64_t>(50000000, period));
		}
		last = t;
	}
	//! the last capture and the next two after it, those not older than oldest
	int Coming(int64_t oldest, int64_t out[3]) const
	{
		int n = 0;
		for (int k = 0; k < 3 && last; k++)
			if (last + k * period >= oldest)
				out[n++] = last + k * period;
		return n;
	}
	int64_t Period() const { return period; }

private:
	int64_t last = 0, period = 33333333;
};

} // namespace q1vt
