// wmr_track.h: the two WMR controllers followed from frame set to frame set (docs/wmr-controllers.md, "Our own tracker"),
// in the order of Microsoft's driver: a controller whose place is known is looked for there; a lost one is searched for
// with the heading last known, then with any; every lost controller's model is tried on the free blobs and the likeliest
// pose is taken first, its blobs taken out for the other one; a doubtful pose waits for the next frame set.
//
// What is believed was measured on a recording of both controllers moving (2026-12-20, 1501 searches) and on 4503
// searches with the IMU's tilt made wrong on purpose: with the blobs within 0.5 px, 4 LEDs were "found" 537 times, 5 LEDs
// 51 times, 6 LEDs 17 times, 7 or more 4 times. So nothing but 7 LEDs starts a controller off, a heading known allows 5,
// a place known 4. A first pose of 4 LEDs with a wrong heading once kept the controller lost for 20 s.
//
// Pure logic over wmr_optical.h and wmr_fusion.h: test_wmr_track.cpp runs it on synthetic sequences.
#pragma once

#include "wmr_fusion.h"

namespace q1opt {

//! Something else that lights up in the CONTROLLER frames: a Touch controller Meta's tracking sees (its LEDs flash on
//! the same exposures). No WMR controller's ring can be within radius of its grip: a pose there is one made of the Touch
//! controller's LEDs (2026-12-18: a WMR controller was taken for a Touch one). Until 2026-12-20 the blobs on rays passing
//! within 15 cm of it were kept out instead: a WMR controller next to it, or in front of it or behind it on a camera's
//! line of sight, lost its own LEDs. In wmr_sandbox (a Touch controller's ring 5-15 cm from the WMR one's) it was found
//! in 262 frame sets of 283 and, out of sight and back next to the Touch one, not found again (95 % 30 mm off, worst 71).
//! Near it (within nearM), the Touch controller's ring of LEDs can pass for part of a WMR one: in wmr_sandbox, with the WMR
//! controller never in sight, searches took 7 to 8 of the Touch controller's LEDs for it (0.6 px) and it was then followed
//! on them, where a WMR controller in sight gives 25 to 30. So there a search needs searchLeds, a track trackLeds.
struct Avoid
{
	V3 p;
	double radius = 0.07; //!< a Touch controller's ring centre is ~5 cm from its grip; a WMR ring beside it, 8 or more
	double nearM = 0.25;
	int searchLeds = 12, trackLeds = 6;
};

//! What a frame set said about one controller
struct Sighting
{
	enum How { kNone, kTracked, kHinted, kFree } how = kNone; //!< kNone: not found
	Result fix;
	int amplitude = 0; //!< the matched blobs' median amplitude (wmr_leds.h)
};

//! What it takes for a pose to be believed
struct Belief
{
	int inliers;
	double rmsPx, score;
	bool operator()(const Result &r) const { return r.ok && r.inliers >= inliers && r.rmsPx <= rmsPx && r.score >= score; }
};

//! How a kind of controller is looked for
struct Tuning
{
	Params prm;
	Belief tracked{4, 0.9, 10}, hinted{5, 0.6, 22}, free{7, 0.6, 32}, doubtful{6, 0.6, 24};
	double trackMaxSigma = 0.06; //!< m: looked for where the filter has it while it is this sure
	double shownSigma = 0.06;    //!< m: and shown there, by the IMU alone, before it is said to be out of sight
	double stillFixM = HandFilter().stillFixM;
	bool bigSpots = false;       //!< its LEDs are larger than kMaxArea up close (wmr.cpp)
	void Set(HandFilter &f) const { f.stillFixM = stillFixM; }
};

//! The PS VR2 Sense: 17 LEDs behind a plastic that spreads their light, seen from almost beside them. Chosen on a recording of a
//! pair swung, aimed up and turned back at the wearer (55 s, 2026-12-26), twice over: as it is, and with the controllers' own blobs
//! taken out, where whatever is found is a lamp or a reflection. As here 69 % of the frame sets and 1 % false; with the WMR ones'
//! angle 63 and 13. Looser residuals (1.2 and 0.9 px, 10 cm) found 77 %, and 21 % false: worn, the controller was thrown by metres.
inline Tuning SenseTuning()
{
	Tuning t;
	t.prm.facing = 0.02;
	t.hinted.score = 26, t.free.score = 36;
	// Its IMU carries it well: with the fixes held back it was 16 mm off after 0.5 s (median; 82 when faster than 1 m/s), a quarter
	// of what the filter says. So it is shown for longer without one.
	t.shownSigma = 0.2;
	// Few LEDs, and not the same ones from one frame set to the next: held still it shook by 0.20 mm (median), 0.07 with this.
	t.stillFixM = 0.006;
	// Held close its LEDs are wide spots, and a millimetre in their places more than a pixel: with the limits of arm's length it was
	// lost there. On a recording of it brought to the headset (60 s): 52 % of the frame sets instead of 42, 121 fixes at 20 to 30 cm
	// instead of 15, as few false ones. Either change alone does little.
	t.prm.nearM = 0.35, t.bigSpots = true;
	return t;
}

class Tracker
{
public:
	Tuning tuning[2];
	//! against what is known (a heading it was followed with, a place it can't have left so fast): a controller at rest,
	//! its LEDs dark, once took 8 LEDs of the other one 25 cm away, 155 degrees off its own heading
	Belief strong{10, 0.6, 50};
	int searches = 0;            //!< run by the last Step
	double reachM = 1.25;        //!< from the head: Microsoft's limit
	double apartM = 0.05;        //!< two rings' centres can't be closer (they are 12 cm wide)

	HandFilter filter[2];
	std::vector<Led> leds[2]; //!< body frame, after SetRing

	void Forget(int h)
	{
		filter[h].Reset();
		pendingNs[h] = 0, misses[h] = 0, trust[h] = 0;
	}
	/*
	 * One frame set, captured at t. awake: the controllers whose LEDs flash. The views' blobs are labelled (View::owner:
	 * the hand). avoid: where no controller can be (Avoid). budget: how many searches may be run (they cost ten times a track). Returns what was found;
	 * the filters have taken it.
	 */
	void Step(std::vector<View> &views, const bool awake[2], int64_t t, const std::vector<Avoid> &avoid, int budget, Sighting out[2])
	{
		for (View &v : views) {
			v.owner.assign(v.rays.size(), -1);
			for (size_t b = 0; b < v.foreign.size() && b < v.rays.size(); b++)
				if (v.foreign[b])
					v.owner[b] = kForeign;
		}
		avoid_ = avoid;
		searches = 0;
		bool todo[2];
		M3 imu[2];
		for (int h = 0; h < 2; h++) {
			out[h] = Sighting();
			todo[h] = awake[h] && leds[h].size() >= 8 && filter[h].Orientation(t, imu[h]);
		}
		// where they are known to be: the surer one first
		Estimate e[2];
		bool known[2];
		for (int h = 0; h < 2; h++)
			known[h] = todo[h] && filter[h].Predict(t, e[h]) && e[h].posSigma < tuning[h].trackMaxSigma;
		const int first = known[1] && (!known[0] || e[1].posSigma < e[0].posSigma);
		for (const int h : {first, 1 - first})
			if (known[h]) {
				const OriInfo info{1 / (e[h].tiltSigma * e[h].tiltSigma), 1 / (e[h].yawSigma * e[h].yawSigma)};
				double dist = 10;
				for (const View &v : views)
					dist = std::min(dist, (e[h].pose.p - v.centre).Norm());
				const double radius = std::max(6.0, std::min(40.0, 191 * 3 * e[h].posSigma / std::max(0.1, dist)));
				const Result r = Track(e[h].pose, leds[h], views, info, radius, tuning[h].prm);
				if (tuning[h].tracked(r) && Place(h, r, views, out, false) && filter[h].Innovation(t, r) < 5)
					Take(h, r, Sighting::kTracked, views, t, out);
			}
		// a doubtful pose of the frame set before, looked for where it was
		for (int h = 0; h < 2; h++)
			if (todo[h] && out[h].how == Sighting::kNone && pendingNs[h]) {
				Pose p;
				p.R = RotY(pendingYaw[h]) * imu[h], p.p = pendingP[h];
				if (t - pendingNs[h] < 100000000) {
					const Result r = Track(p, leds[h], views, OriInfo{1 / (0.03 * 0.03), 1 / (0.03 * 0.03)}, 25, tuning[h].prm);
					if (tuning[h].hinted(r) && Place(h, r, views, out, true))
						Take(h, r, Sighting::kFree, views, t, out);
				}
				pendingNs[h] = 0;
			}
		// the lost ones: each model on the free blobs, the likeliest pose first
		Result found[2];
		Sighting::How how[2] = {Sighting::kNone, Sighting::kNone};
		for (int k = 0; k < 2 && budget > 0; k++) {
			const int h = (k + turn) & 1;
			if (!todo[h] || out[h].how != Sighting::kNone)
				continue;
			if (known[h] && filter[h].Resting() && misses[h] % 10 != 9)
				continue; // put down, out of the cameras' sight: it is where it was
			budget--, searches++;
			how[h] = Look(h, imu[h], views, t, found[h]);
		}
		turn ^= 1;
		for (int k = 0; k < 2; k++) {
			int h = -1;
			for (int i = 0; i < 2; i++)
				if (how[i] != Sighting::kNone && (h < 0 || found[i].score > found[h].score))
					h = i;
			if (h < 0)
				break;
			const Sighting::How w = how[h];
			how[h] = Sighting::kNone;
			bool clash = false; // its blobs went to the other one meanwhile
			for (const Match &m : found[h].matches)
				clash = clash || views[m.view].owner[m.blob] >= 0;
			if (clash && Look(h, imu[h], views, t, found[h]) == Sighting::kNone)
				continue;
			if (!Place(h, found[h], views, out, true))
				continue;
			if (w == Sighting::kFree && !tuning[h].free(found[h])) {
				pendingNs[h] = t, pendingP[h] = found[h].pose.p, pendingYaw[h] = YawBetween(found[h].pose.R, imu[h]);
				continue;
			}
			Take(h, found[h], w, views, t, out);
		}
		for (int h = 0; h < 2; h++)
			misses[h] = out[h].how == Sighting::kNone && todo[h] ? misses[h] + 1 : 0;
	}
	static const int kForeign = 2; //!< View::owner of a blob of something else (View::foreign)

private:
	//! whether a search's pose goes with what is known of the controller: its heading, and the way it can have gone
	bool Likely(int h, const Result &r, const M3 &imu, int64_t t) const
	{
		Estimate e;
		double yaw, sigma;
		if (!filter[h].Heading(t, yaw, sigma))
			return true;
		if (sigma < 0.35 && fabs(remainder(YawBetween(r.pose.R, imu) - yaw, 2 * M_PI)) > 4 * sigma + 0.1)
			return false;
		const double dt = (t - filter[h].LastFix()) * 1e-9;
		if (filter[h].Predict(t, e) && (e.pose.p - r.pose.p).Norm() > 5 * e.posSigma + 0.05)
			return false;
		return dt > 10 || (r.pose.p - lastP[h]).Norm() < 0.2 + 4 * dt;
	}
	//! Whether a pose that goes against what is known is believed all the same: the better the controller was followed
	//! since it was found, the more it takes (a wrong first pose must not keep the right one out: 2026-12-20, 60 s lost)
	bool Outweighs(int h, const Result &r) const
	{
		const Belief &free = tuning[h].free;
		return strong(r) || (free(r) && r.score > free.score + trust[h]);
	}
	//! a search: with the heading last known while it is, every third time with any (it may be wrong)
	Sighting::How Look(int h, const M3 &imu, const std::vector<View> &views, int64_t t, Result &r)
	{
		double yaw, sigma;
		Estimate e;
		// the filter's orientation holds the tilt the LEDs taught; else the IMU's own, good to 2 degrees
		const bool oriented = filter[h].Predict(t, e);
		const M3 ori = oriented ? e.pose.R : imu;
		const double tilt = oriented ? std::max(0.01, std::min(0.035, 2 * e.tiltSigma)) : 0.035, none = 0;
		if (oriented && filter[h].Heading(t, yaw, sigma) && sigma < 0.35 && misses[h] % 3 != 2) {
			r = Search(ori, tilt, leds[h], views, tuning[h].prm, &none, 3 * sigma + 0.05, (unsigned)misses[h]);
			return tuning[h].hinted(r) && (Likely(h, r, imu, t) || Outweighs(h, r)) ? Sighting::kHinted : Sighting::kNone;
		}
		r = Search(ori, tilt, leds[h], views, tuning[h].prm, nullptr, M_PI, (unsigned)misses[h]);
		// doubtful ones only once a heading is known: the same lamps give the same wrong pose on the next frame set too
		return (tuning[h].free(r) || (oriented && tuning[h].doubtful(r))) && (Likely(h, r, imu, t) || Outweighs(h, r)) ? Sighting::kFree : Sighting::kNone;
	}
	//! whether the controller can be there: within reach, not inside the other one nor a Touch controller, and seen well
	//! enough for a pose next to a Touch controller (search: found by a search, not tracked from where it was)
	bool Place(int h, const Result &r, const std::vector<View> &views, const Sighting out[2], bool search) const
	{
		V3 head;
		for (const View &v : views)
			head = head + v.centre * (1.0 / views.size());
		const V3 ring = r.pose.p + r.pose.R * leds[h][0].ring;
		if ((ring - head).Norm() > reachM)
			return false;
		for (const Avoid &a : avoid_) {
			const double d = (ring - a.p).Norm();
			if (d < a.radius || (d < a.nearM && r.inliers < (search ? a.searchLeds : a.trackLeds)))
				return false;
		}
		if (out[1 - h].how == Sighting::kNone)
			return true;
		const Pose &o = out[1 - h].fix.pose;
		return (o.p + o.R * leds[1 - h][0].ring - ring).Norm() > apartM;
	}
	void Take(int h, const Result &r, Sighting::How how, std::vector<View> &views, int64_t t, Sighting out[2])
	{
		std::vector<int> amp;
		for (const Match &m : r.matches) {
			views[m.view].owner[m.blob] = h;
			if (!views[m.view].amplitude.empty())
				amp.push_back(views[m.view].amplitude[m.blob]);
		}
		if (!amp.empty()) {
			std::nth_element(amp.begin(), amp.begin() + amp.size() / 2, amp.end());
			out[h].amplitude = amp[amp.size() / 2];
		}
		double yaw, sigma;
		M3 imu;
		if (how == Sighting::kFree && filter[h].Orientation(t, imu) && filter[h].Heading(t, yaw, sigma) &&
		    fabs(remainder(YawBetween(r.pose.R, imu) - yaw, 2 * M_PI)) > 4 * sigma + 0.1)
			trust[h] = 0; // another heading: from nothing again
		trust[h] = std::min(100.0, trust[h] + 0.5 * std::max(0, r.inliers - 5));
		filter[h].Correct(t, r, how != Sighting::kTracked);
		out[h].how = how, out[h].fix = r, lastP[h] = r.pose.p;
		pendingNs[h] = 0;
	}
	std::vector<Avoid> avoid_; //!< the last Step's
	int turn = 0, misses[2] = {};
	double trust[2] = {}; //!< how well each was followed since its heading was found (LEDs past five, halved, summed)
	int64_t pendingNs[2] = {};
	V3 pendingP[2], lastP[2];
	double pendingYaw[2] = {};
};

} // namespace q1opt
