// wmr_track.h: the WMR controllers followed from frame to frame (docs/wmr-controllers.md, "Optical tracking"): per hand
// the last optical pose, its velocity and the heading the IMU lacks; each CONTROLLER frame set is tracked from the
// IMU's orientation and the predicted position, or, when the controller was lost, searched for from scratch (one hand
// per frame set: a search costs up to ~100 ms on the headset). Pure logic over wmr_optical.h: test_wmr_optical.cpp runs
// it on a synthetic sequence.
#pragma once

#include "wmr_optical.h"

namespace q1opt {

struct HandInput
{
	bool connected = false;
	M3 imu;                //!< the IMU's orientation at the capture (gravity-aligned, heading arbitrary)
	std::vector<Led> leds; //!< body frame
};

struct HandFix
{
	bool valid = false;
	int64_t captureNs = 0; //!< the frame set's capture (CLOCK_MONOTONIC)
	Pose pose;             //!< body frame in the world at the capture
	V3 velocity;           //!< m/s, smoothed
	double heading = 0;    //!< world heading minus the IMU's: world = Ry(heading) * imu
	int inliers = 0;
	double rmsPx = 0;
	double peak = 0;       //!< mean peak brightness of the matched blobs (0..255): the LEDs' pulse follows it
};

class Tracker
{
public:
	Params prm;
	//! a fix older than this is not tracked from: searched for again
	int64_t keepNs = 300000000;

	//! One frame set: views (rays in the world, owner cleared), the hands' IMU. Returns the hands found in it.
	int Step(std::vector<View> &views, const HandInput in[2], int64_t captureNs)
	{
		for (View &v : views)
			v.owner.assign(v.rays.size(), -1);
		int found = 0;
		bool searched = false;
		// tracked hands first (cheap, and their blobs are then out of the search)
		for (int pass = 0; pass < 2; pass++)
			for (int h = 0; h < 2; h++) {
				const int hand = (h + searchTurn) & 1;
				if (!in[hand].connected || in[hand].leds.size() < 4) {
					fix[hand].valid = false;
					continue;
				}
				const bool tracking = fix[hand].valid && captureNs - fix[hand].captureNs < keepNs;
				if (tracking != (pass == 0))
					continue;
				Result r;
				if (tracking) {
					const double dt = (captureNs - fix[hand].captureNs) * 1e-9;
					Pose pred;
					pred.R = RotY(fix[hand].heading) * in[hand].imu;
					pred.p = fix[hand].pose.p + fix[hand].velocity * dt;
					r = Track(pred, pred.R, in[hand].leds, views, prm);
				} else {
					if (searched)
						continue;
					searched = true;
					r = Acquire(in[hand].imu, in[hand].leds, views, prm);
				}
				tried[hand] = r;
				if (!r.ok) {
					if (tracking && captureNs - fix[hand].captureNs >= keepNs)
						fix[hand].valid = false;
					continue;
				}
				Take(hand, r, views, in[hand].imu, captureNs, tracking);
				found++;
			}
		searchTurn ^= 1; // the other hand searches first next time
		return found;
	}
	const HandFix &Fix(int hand) const { return fix[hand]; }
	//! the last attempt on a hand, found or not (how many LEDs it explained of how many expected, its RMS)
	const Result &LastTry(int hand) const { return tried[hand]; }
	void Forget(int hand) { fix[hand] = HandFix(); }

private:
	void Take(int hand, const Result &r, std::vector<View> &views, const M3 &imu, int64_t captureNs, bool tracking)
	{
		HandFix &f = fix[hand];
		double peak = 0;
		for (const Match &m : r.matches) {
			views[m.view].owner[m.blob] = hand;
			peak += views[m.view].blobs.empty() ? 0 : views[m.view].blobs[m.blob].peak;
		}
		if (tracking && f.valid) {
			const double dt = (captureNs - f.captureNs) * 1e-9;
			if (dt > 1e-3) {
				V3 v = (r.pose.p - f.pose.p) * (1 / dt);
				f.velocity = f.velocity + (v - f.velocity) * 0.5;
			}
		} else {
			f.velocity = V3();
		}
		f.valid = true;
		f.captureNs = captureNs;
		f.pose = r.pose;
		f.heading = YawBetween(r.pose.R, imu);
		f.inliers = r.inliers;
		f.rmsPx = r.rmsPx;
		f.peak = r.matches.empty() ? 0 : peak / r.matches.size();
	}
	HandFix fix[2];
	Result tried[2];
	int searchTurn = 0;
};

//! The LEDs' pulse length (1..399, the controller's unit) from what the cameras see: full while the controller is not
//! found (user, 2026-12-18: as Windows, the LEDs at full brightness when the headset does not see them), then towards
//! blobs bright but not saturated.
inline int NextPulse(int pulse, bool found, double peak)
{
	if (!found)
		return 399;
	if (peak > 235)
		pulse -= std::max(1, pulse / 8);
	else if (peak < 150)
		pulse += std::max(1, pulse / 8);
	return pulse < 20 ? 20 : pulse > 399 ? 399 : pulse;
}

} // namespace q1opt
