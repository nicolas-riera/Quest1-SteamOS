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
	//! The IMU's tilt, corrected from the LEDs: a fix explaining this many LEDs is fitted again without the IMU's
	//! orientation, and this share of the difference (about the horizontal axes; the heading has its own) goes into the
	//! hand's correction. Measured on three recordings (2026-12-19, tools/headset-dev/wmr_replay.cpp --orient, 7153 fixes):
	//! the LEDs' orientation 1.8 degrees of tilt from the IMU's at rest (median; nearly the same direction for both
	//! controllers in the world, so the tracking space's up against the IMU's gravity, not the IMU's mounting), 2.7 while
	//! turning fast, and only on the frame sets found. A few degrees put the LEDs 2-3 px off at 50 cm, past matchPx, and
	//! the tracking weighs the IMU's tilt at 150 px per radian: the fix explained a quarter of the LEDs and was lost.
	int tiltLearnMinInliers = 8;
	double tiltLearnRate = 0.1;
	double tiltLearnMax = 0.15; //!< radians: a larger difference is a wrong fit, not the IMU
	//! A search's pose that explains the LEDs likely to show (Params::searchLikelyFrac) but not the strict share of all
	//! those facing a camera is taken only if the next frame set, within confirmNs, tracks it within 3 confirmSigma
	int64_t confirmNs = 100000000;
	double confirmSigma = 0.02;
	//! a search's pose this close to the other controller (its fix of the last otherNs, or its prediction) is refused
	double otherM = 0.08;
	int64_t otherNs = 500000000;
	//! a pose farther than this from the head (the cameras' mean centre) is refused: no arm holds a controller there
	//! (2026-12-19, recordings replayed: 130 fixes of 12622 more than 1 m from the head, each a ring fitted to lamps or
	//! to a few LEDs from a wrong prediction, and the position filter dragged along)
	double reachM = 1.1;
	bool rescueSearch = true; //!< a failed tracked try searched for at once (Step)
	//! at most this often per hand: on the headset every failed frame set searched took the optical thread from 8-11 to
	//! 21-24 ms a frame set, a third of them dropped, and SteamVR lagged (2026-12-19, worn)
	int64_t rescueEveryNs = 100000000;
	int64_t rescueNs[2] = {};
	int rescues = 0;          //!< fixes from it (statistics)

	//! One frame set: views (rays in the world), the hands' IMU and prediction, the lights to keep out. Returns the
	//! hands found in it.
	int Step(std::vector<View> &views, const HandInput in[2], int64_t captureNs,
	         const std::vector<Avoid> &avoid = std::vector<Avoid>())
	{
		for (View &v : views)
			v.owner.assign(v.rays.size(), -1);
		// a Touch controller's blobs: out of everything. They were left to a tracked hand predicted near the Touch, but
		// a hand fitted onto a Touch's LEDs is then predicted there, and stayed on it (2026-12-19, worn: "the right WMR
		// controller keeps getting stuck on the Touch controllers"). A WMR controller held next to a Touch loses those
		// few blobs; nobody holds both in one hand.
		for (const Avoid &a : avoid) {
			for (View &v : views)
				for (size_t b = 0; b < v.rays.size(); b++) {
					const V3 to = a.p - v.centre;
					const double along = to.Dot(v.rays[b]);
					if (along > 0 && (to - v.rays[b] * along).Norm() < a.radius)
						v.owner[b] = kAvoided;
				}
		}
		M3 imu[2]; // the IMU's orientation with the tilt the LEDs taught
		for (int h = 0; h < 2; h++)
			imu[h] = tiltCorr[h] * in[h].imu;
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
				bool rescued = false;
				if (tracking) {
					Pose pred;
					pred.R = RotY(heading[hand]) * imu[hand];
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
					// the prediction can be sure of itself and far off: in the tracked frame sets lost of a worn recording
					// (2026-12-19, swinging), a search from scratch found the controller in 551 of 903, its orientation the
					// IMU's within 2 degrees but its position 26-34 cm (median) from the prediction, which claimed 2 cm.
					// While the prediction claimed that, the tracker kept tracking from it and never searched: losses of
					// 11-30 frame sets and more. So a failed tracked try is searched for at once, with the heading as a
					// hint, and taken on a search's own strict share (no likely-share pose, no distance to the prediction)
					if (!r.ok && rescueSearch && !searched && !in[hand].noSearch && captureNs - rescueNs[hand] >= rescueEveryNs) {
						searched = true;
						rescueNs[hand] = captureNs;
						Result sr = Acquire(imu[hand], in[hand].leds, views, prm, &heading[hand], hintTol);
						if (sr.ok)
							r = sr, rescued = true;
					}
				} else if (pendingNs[hand] && captureNs - pendingNs[hand] < confirmNs) {
					// a search's pose a frame set ago that only explained the LEDs likely to show: tracked from it now,
					// it is taken (another light, or a ring turned, does not follow the IMU's turn and stay put)
					Pose pred;
					pred.R = RotY(pendingHeading[hand]) * imu[hand];
					pred.p = pending[hand].p;
					double dist = 10;
					for (const View &v : views)
						dist = std::min(dist, (pred.p - v.centre).Norm());
					Params p2 = prm;
					p2.trackPx = std::max(prm.trackPx, std::min(40.0, 191 * (3 * confirmSigma + 0.004) / std::max(0.1, dist)));
					r = Track(pred, pred.R, in[hand].leds, views, p2);
					if (r.ok && (r.pose.p - pending[hand].p).Norm() > 3 * confirmSigma)
						r.ok = false;
					pendingNs[hand] = 0;
				} else {
					if (searched || in[hand].noSearch)
						continue;
					searched = true;
					if (haveHeading[hand] && captureNs - headingNs[hand] < hintMaxAgeNs) {
						const double tol = hintTol + hintDriftPerS * (captureNs - headingNs[hand]) * 1e-9;
						r = Acquire(imu[hand], in[hand].leds, views, prm, &heading[hand], std::min(hintMaxTol, tol));
					} else {
						r = Acquire(imu[hand], in[hand].leds, views, prm);
					}
				}
				// a search's pose far from where the position filter still puts the controller: another pose of the ring
				// that fits, or other lights
				if (!tracking && (r.ok || r.maybe) && in[hand].havePred && in[hand].predSigma < 0.15 &&
				    (r.pose.p - in[hand].predP).Norm() > 3 * in[hand].predSigma + 0.05)
					r.ok = r.maybe = false;
				// nor where the other controller is: the two rings are mirror images, and a search fitted one's LEDs to the
				// other (2026-12-19, recordings replayed: a search for the LEDs likely to show put a controller on the
				// other 149 times, 3 without)
				if ((!tracking || rescued) && (r.ok || r.maybe) && NearOther(hand, in, r.pose.p, captureNs))
					r.ok = r.maybe = false;
				if ((r.ok || r.maybe) && !InReach(views, r.pose.p))
					r.ok = r.maybe = false;
				// nor on a Touch controller Meta's tracking has (its blobs are kept out above; a pose there is the ring
				// fitted to what is left of its LEDs)
				for (const Avoid &a : avoid)
					if ((r.ok || r.maybe) && (r.pose.p - a.p).Norm() < otherM)
						r.ok = r.maybe = false;
				// tracked onto the other controller found in this same frame set: one of them is wrong, the one tracked second
				if (tracking && r.ok && fix[1 - hand].valid && fix[1 - hand].captureNs == captureNs &&
				    (fix[1 - hand].pose.p - r.pose.p).Norm() < otherM)
					r.ok = false;
				tried[hand] = r;
				if (!r.ok && r.maybe) { // to confirm on the next frame set
					pending[hand] = r.pose;
					pendingHeading[hand] = YawBetween(r.pose.R, imu[hand]);
					pendingNs[hand] = captureNs;
				}
				if (!r.ok) {
					if (captureNs - fix[hand].captureNs >= keepNs && !(in[hand].havePred && in[hand].predSigma < predMaxSigma))
						fix[hand].valid = false;
					continue;
				}
				LearnTilt(hand, r, in[hand].leds, views, imu[hand]);
				Take(hand, r, views, imu[hand], captureNs, tracking && !rescued);
				rescues += rescued;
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
		tiltCorr[hand] = M3();
		pendingNs[hand] = 0;
	}
	//! The fix as it was before this frame set's Step (HybridTracker, replacing a fix it found wrong)
	void Restore(int hand, const HandFix &f, double head)
	{
		fix[hand] = f;
		heading[hand] = head;
	}
	//! A pose found another way (HybridTracker, wmr_constellation.h: the blobs still labelled with the controller's
	//! LEDs) taken as this frame set's fix. imu: the IMU's orientation as HandInput gives it.
	void Accept(int hand, const Result &r, std::vector<View> &views, const M3 &imu, int64_t captureNs)
	{
		const bool tracking = fix[hand].valid && captureNs - fix[hand].captureNs < keepNs;
		Take(hand, r, views, tiltCorr[hand] * imu, captureNs, tracking);
		tried[hand] = r;
	}
	//! within reachM of the head
	bool InReach(const std::vector<View> &views, const V3 &p) const
	{
		if (views.empty())
			return true;
		V3 head;
		for (const View &v : views)
			head = head + v.centre;
		return (p - head * (1.0 / views.size())).Norm() < reachM;
	}
	//! the correction the LEDs taught the IMU's orientation (world = Ry(heading) * TiltCorrection * imu)
	const M3 &TiltCorrection(int hand) const { return tiltCorr[hand]; }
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
	//! within otherM of the other controller: its fix of the last otherNs, or the position filter's prediction
	bool NearOther(int hand, const HandInput in[2], const V3 &p, int64_t captureNs) const
	{
		const int o = 1 - hand;
		if (!in[o].connected)
			return false;
		if (fix[o].valid && captureNs - fix[o].captureNs < otherNs && (fix[o].pose.p - p).Norm() < otherM)
			return true;
		return in[o].havePred && in[o].predSigma < 0.05 && (in[o].predP - p).Norm() < otherM;
	}
	V3 Predicted(int hand, const HandInput &in, int64_t captureNs) const
	{
		if (in.havePred)
			return in.predP;
		const HandFix &f = fix[hand];
		return f.pose.p + f.velocity * ((captureNs - f.captureNs) * 1e-9);
	}
	//! A fix's orientation from its LEDs alone against the IMU's (with the tilt taught so far): part of the difference
	//! about the IMU frame's horizontal axes goes into the correction. Before Take: the fix's blobs are still free.
	void LearnTilt(int hand, const Result &r, const std::vector<Led> &leds, const std::vector<View> &views, const M3 &imuC)
	{
		if (r.inliers < tiltLearnMinInliers)
			return;
		Params free = prm;
		free.tiltWeight = free.yawWeight = 0;
		free.maxTilt = free.maxYaw = 10;
		const Result f = Fit(r.pose, leds, views, imuC, free, prm.acquirePx, true);
		if (f.inliers < tiltLearnMinInliers || f.rmsPx > prm.maxRmsPx)
			return;
		// the small rotation from the IMU's orientation to the LEDs', in the IMU's world: LEDs = Ry(h) * Exp(e) * imuC
		const M3 h = RotY(YawBetween(r.pose.R, imuC));
		const M3 E = h.T() * f.pose.R * imuC.T();
		const V3 e(0.5 * (E.m[2][1] - E.m[1][2]), 0.5 * (E.m[0][2] - E.m[2][0]), 0.5 * (E.m[1][0] - E.m[0][1]));
		if (e.Norm() > tiltLearnMax)
			return;
		tiltCorr[hand] = Exp(V3(e.x, 0, e.z) * tiltLearnRate) * tiltCorr[hand];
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
	M3 tiltCorr[2];
	Pose pending[2]; //!< a search's pose waiting for the next frame set (Result::maybe)
	double pendingHeading[2] = {};
	int64_t pendingNs[2] = {};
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

} // namespace q1opt
