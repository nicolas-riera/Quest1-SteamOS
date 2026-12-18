// wmr_track.h: the WMR controllers followed from frame to frame (docs/wmr-controllers.md, "Optical tracking"): per hand
// the last optical pose and the heading the IMU lacks. Each CONTROLLER frame set is tracked from the IMU's orientation
// and the position the position filter (wmr_fusion.h) predicts at the capture, or, when the controller was lost,
// searched for (one hand per frame set: a search costs tens of ms on the headset), with the last heading as a hint.
// Also: the Touch controllers' LEDs kept out, the LEDs' pulse and phase. Pure logic over wmr_optical.h:
// test_wmr_optical.cpp runs it on synthetic sequences.
#pragma once

#include "wmr_optical.h"

#include <limits.h>

namespace q1opt {

struct HandInput
{
	bool connected = false;
	M3 imu;                //!< the IMU's orientation at the capture (gravity-aligned, heading arbitrary)
	std::vector<Led> leds; //!< body frame
	//! the position filter's position at the capture (wmr_fusion.h), and its standard deviation (metres)
	bool havePred = false;
	V3 predP;
	double predSigma = 0;
	//! at rest (StillDetector): tracked from the prediction only, never searched for
	bool noSearch = false;
};

//! Something else that lights up in the CONTROLLER frames: a Touch controller Meta's tracking sees (its LEDs flash on
//! the same exposures), a sphere around its grip
struct Avoid
{
	V3 p;
	double radius = 0.15;
};

struct HandFix
{
	bool valid = false;
	int64_t captureNs = 0; //!< the frame set's capture (CLOCK_MONOTONIC)
	Pose pose;             //!< body frame in the world at the capture
	V3 velocity;           //!< m/s, from the fixes alone (the tracking's prediction without the position filter)
	double heading = 0;    //!< world heading minus the IMU's: world = Ry(heading) * imu
	int inliers = 0;
	double rmsPx = 0;
	double peak = 0;       //!< mean peak brightness of the matched blobs (0..255): the LEDs' pulse follows it
	double brightness = 0; //!< mean summed brightness of the matched blobs: the LEDs' phase follows it
	double distance = 0;   //!< metres to the nearest camera that saw it
	bool searched = false; //!< found by a search (not tracked from the frame set before)
};

class Tracker
{
public:
	Params prm;
	//! a fix older than this is not tracked from without the position filter: searched for again
	int64_t keepNs = 300000000;
	//! tracked from the position filter's prediction while it is this sure (metres, one standard deviation)
	double predMaxSigma = 0.05;
	//! the search's heading hint: within this of the last fix's heading, plus the IMU's drift since (per second), up to
	//! hintMaxTol; past hintMaxAgeNs a search without the hint (a ring turned a quarter about its axis can fit the blobs
	//! nearly as well as the truth: only the search over every heading, keeping the pose that explains most, tells)
	double hintTol = 0.2, hintDriftPerS = 0.02, hintMaxTol = 0.6;
	int64_t hintMaxAgeNs = 20000000000ll;

	//! One frame set: views (rays in the world), the hands' IMU and prediction, the lights to keep out. Returns the
	//! hands found in it.
	int Step(std::vector<View> &views, const HandInput in[2], int64_t captureNs,
	         const std::vector<Avoid> &avoid = std::vector<Avoid>())
	{
		for (View &v : views)
			v.owner.assign(v.rays.size(), -1);
		// a Touch controller's blobs: out of the searches, and out of a tracked hand's matching unless that hand is
		// near it (then its own prediction and the IMU's orientation tell them apart)
		for (const Avoid &a : avoid) {
			bool near = false;
			for (int h = 0; h < 2; h++)
				if (in[h].connected && Tracking(h, in[h], captureNs) && (Predicted(h, in[h], captureNs) - a.p).Norm() < a.radius + 0.1)
					near = true;
			if (near)
				continue;
			for (View &v : views)
				for (size_t b = 0; b < v.rays.size(); b++) {
					const V3 to = a.p - v.centre;
					const double along = to.Dot(v.rays[b]);
					if (along > 0 && (to - v.rays[b] * along).Norm() < a.radius)
						v.owner[b] = kAvoided;
				}
		}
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
				const bool tracking = Tracking(hand, in[hand], captureNs);
				if (tracking != (pass == 0))
					continue;
				triedTracking[hand] = tracking;
				Result r;
				if (tracking) {
					Pose pred;
					pred.R = RotY(heading[hand]) * in[hand].imu;
					pred.p = Predicted(hand, in[hand], captureNs);
					// the search radius from the prediction's spread, at the nearest camera
					double dist = 10;
					for (const View &v : views)
						dist = std::min(dist, (pred.p - v.centre).Norm());
					Params p2 = prm;
					const double sigma = in[hand].havePred ? in[hand].predSigma : 0.01;
					p2.trackPx = std::max(prm.trackPx, std::min(40.0, 191 * (3 * sigma + 0.004) / std::max(0.1, dist)));
					if (in[hand].havePred && in[hand].predSigma < prm.trackPredictedSigma)
						p2.trackMinSeenFrac = prm.trackMinSeenFracPredicted;
					r = Track(pred, pred.R, in[hand].leds, views, p2);
				} else {
					if (searched || in[hand].noSearch)
						continue;
					searched = true;
					if (haveHeading[hand] && captureNs - headingNs[hand] < hintMaxAgeNs) {
						const double tol = hintTol + hintDriftPerS * (captureNs - headingNs[hand]) * 1e-9;
						r = Acquire(in[hand].imu, in[hand].leds, views, prm, &heading[hand], std::min(hintMaxTol, tol));
					} else {
						r = Acquire(in[hand].imu, in[hand].leds, views, prm);
					}
				}
				// a search's pose far from where the position filter still puts the controller: another pose of the ring
				// that fits, or other lights
				if (!tracking && r.ok && in[hand].havePred && in[hand].predSigma < 0.15 &&
				    (r.pose.p - in[hand].predP).Norm() > 3 * in[hand].predSigma + 0.05)
					r.ok = false;
				tried[hand] = r;
				if (!r.ok) {
					if (captureNs - fix[hand].captureNs >= keepNs && !(in[hand].havePred && in[hand].predSigma < predMaxSigma))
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
	//! whether that attempt was tracking (from a prediction) rather than a search
	bool LastTryTracked(int hand) const { return triedTracking[hand]; }
	//! the heading the last fix gave (world = Ry(heading) * imu), kept after the controller is lost
	bool Heading(int hand, double &h) const
	{
		h = heading[hand];
		return haveHeading[hand];
	}
	void Forget(int hand)
	{
		fix[hand] = HandFix();
		haveHeading[hand] = false;
	}
	static const int kAvoided = 2; //!< View::owner of a blob kept out

private:
	bool Tracking(int hand, const HandInput &in, int64_t captureNs) const
	{
		if (!haveHeading[hand])
			return false;
		if (in.havePred && in.predSigma < predMaxSigma)
			return true;
		return fix[hand].valid && captureNs - fix[hand].captureNs < keepNs;
	}
	V3 Predicted(int hand, const HandInput &in, int64_t captureNs) const
	{
		if (in.havePred)
			return in.predP;
		const HandFix &f = fix[hand];
		return f.pose.p + f.velocity * ((captureNs - f.captureNs) * 1e-9);
	}
	void Take(int hand, const Result &r, std::vector<View> &views, const M3 &imu, int64_t captureNs, bool tracking)
	{
		HandFix &f = fix[hand];
		double peak = 0, sum = 0, dist = 10;
		for (const Match &m : r.matches) {
			views[m.view].owner[m.blob] = hand;
			if (!views[m.view].blobs.empty()) {
				peak += views[m.view].blobs[m.blob].peak;
				sum += views[m.view].blobs[m.blob].sum;
			}
			dist = std::min(dist, (r.pose.p - views[m.view].centre).Norm());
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
		f.searched = !tracking;
		f.captureNs = captureNs;
		f.pose = r.pose;
		f.heading = YawBetween(r.pose.R, imu);
		f.inliers = r.inliers;
		f.rmsPx = r.rmsPx;
		f.peak = r.matches.empty() ? 0 : peak / r.matches.size();
		f.brightness = r.matches.empty() ? 0 : sum / r.matches.size();
		f.distance = dist;
		heading[hand] = f.heading;
		headingNs[hand] = captureNs;
		haveHeading[hand] = true;
	}
	HandFix fix[2];
	Result tried[2];
	bool triedTracking[2] = {};
	double heading[2] = {};
	int64_t headingNs[2] = {};
	bool haveHeading[2] = {};
	int searchTurn = 0;
};

//! The LEDs' pulse length (1..399, the controller's unit) from what the cameras see: full while the controller is not
//! found (user, 2026-12-18: as Windows, the LEDs at full brightness when the headset does not see them), then towards
//! blobs bright but not saturated. Not under kMinPulse: measured on the headset (2026-12-18, both controllers held
//! still, the pulse stepped from 30 to 399, tools/headset-dev/wmr-pulse-sweep.patch): at 40 cm, tracked in 2-3 frame
//! sets of 30 at 30, about half at 100-160 (blobs of 2.6 px, peak 135), 80-95 % at 250-399, where the blobs were still
//! only 3.5-5 px; at arm's length the right one 60-75 % at 250-399, less below. Bright is not what loses it.
inline const int kMinPulse = 250;
inline int NextPulse(int pulse, bool found, double peak)
{
	if (!found)
		return 399;
	if (peak > 235)
		pulse -= std::max(1, pulse / 8);
	else if (peak < 150)
		pulse += std::max(1, pulse / 8);
	return pulse < kMinPulse ? kMinPulse : pulse > 399 ? 399 : pulse;
}

//! When the LEDs flash against the exposure, followed from the images (Windows does it too: OpticalSyncProcessor). The
//! controller's clock is known through the Bluetooth link's fastest reports only, and at a fixed phase the LEDs'
//! brightness wandered from 200 to 2,600 bright pixels over minutes (2026-12-18): the flash slid against the exposure.
//! q1wmrd sends the flash alternately `dither` later and earlier; the brighter side, frame set after frame set, says
//! which way to move. A controller not found for a second may be one whose flash slid out: the phase is then tried
//! further and further from the last good one on every other frame set (the last good one in between). Found at a
//! tried phase, the next frame set at the last good one decides: found there too, the controller had only been out of
//! view, and the phase stays (2026-12-18, first recording: taking the phase it was found at moved the right
//! controller's by 3 to 5 ms at each return into view, to the 8 ms limit, where it was found as often as at 0).
class LedPhase
{
public:
	int ditherUs = 300;
	int pairs = 16;      //!< pairs of frame sets averaged per step
	int maxAdjUs = 8000; //!< the adjustment stays within this of the measured phase (q1wmrd's kLedPhaseNs)

	//! the adjustment q1wmrd should use for its next packets
	int Adj() const { return searching && !confirming ? std::max(-maxAdjUs, std::min(maxAdjUs, centre + sweep)) : centre; }
	int Centre() const { return centre; }
	bool Searching() const { return searching; }

	//! One frame set for this controller. adjUs and ditherUs: what q1wmrd used for its exposure (from its led_sent ring;
	//! known false when the packet is not found); found: the controller found in it, and its blobs' mean brightness.
	void Frame(int64_t captureNs, bool known, int adjUs, int dither, bool found, double brightness)
	{
		frames++;
		if (searching && known && confirming && adjUs == centre) {
			// the first frame set back at the last good phase since found at another: found here too, it was out of view
			if (!found)
				centre = candidate, acc = 0, n = 0;
			searching = confirming = false;
		} else if (found && searching && known && !confirming) {
			if (adjUs == centre)
				searching = false;
			else
				confirming = true, candidate = adjUs;
		}
		// a pair: this frame set and the one before at the same phase, the dither on either side. A side not found while
		// the controller is in view (found a frame set ago) counts as dark: the strongest sign (2026-12-18, the left
		// controller found on every other frame set only, its phase at the edge of the flash's window, the loop never
		// moved because it took only pairs found on both sides)
		const bool inView = found || (lastFound && captureNs - lastFound < 100000000);
		if (inView && (found || prevFound) && known && prevKnown && prevAdj == adjUs && dither != prevDither &&
		    brightness + prevB > 0) {
			// later minus earlier, relative
			const double e = (brightness - prevB) / (brightness + prevB) * (dither > prevDither ? 1 : -1);
			acc += e, n++;
			if (n >= pairs) {
				const double m = acc / n;
				if (fabs(m) > 0.03)
					centre += (int)lrint(std::max(-0.5, std::min(0.5, m)) * ditherUs);
				centre = std::max(-maxAdjUs, std::min(maxAdjUs, centre));
				acc = 0, n = 0;
			}
		}
		if (found) {
			lastFound = captureNs;
		} else if (lastFound && captureNs - lastFound > 1000000000 && !searching) {
			step = 0;
			searching = true;
		}
		if (confirming) {
			sweep = 0;
		} else if (searching) {
			// every other frame set the last good phase, in between +1, -1, +2, -2 ... +5, -5 ms, again and again
			if (frames & 1) {
				step = (step + 1) % 10;
				const int k = step / 2 + 1;
				sweep = (step & 1 ? -k : k) * 1000;
			} else {
				sweep = 0;
			}
		}
		prevFound = found, prevKnown = known, prevAdj = adjUs, prevDither = dither, prevB = brightness;
	}

private:
	int centre = 0, sweep = 0, step = 0;
	bool searching = false, confirming = false;
	int candidate = 0; //!< while confirming: the phase it was found at
	int64_t lastFound = 0;
	int64_t frames = 0;
	double acc = 0;
	int n = 0;
	bool prevFound = false, prevKnown = false;
	int prevAdj = 0, prevDither = 0;
	double prevB = 0;
};

} // namespace q1opt
