// Whether a controller that lies still is held in a hand, for the switch between controllers and hands
// (controllers_update.cpp). Nothing here but the decision: tested by test_hand_hold.cpp.
#pragma once

#include <math.h>
#include <stdint.h>

namespace q1hand
{

//! A hand seen at a controller: its palm this close to where the controller was put down.
constexpr double kAtControllerM = 0.12;
//! A hand this close to a controller that lies is near it: it does not become the device, and neither does the other hand.
//! 2026-12-23 (user): the hands beside the controllers, not touching them, still switched to the hands (12 cm until then).
//! Nothing is seen of the watch: the controllers are drawn where they lie, and the hands come once both are away.
constexpr double kNearControllerM = 0.25;
//! ... for this long, with holes of up to kHoldGapS in the hand's tracking (a hand around a controller is often lost).
constexpr double kHoldS = 0.4, kHoldGapS = 0.25;
//! A controller awake that no camera has seen yet: held still this long before it counts as put down.
constexpr double kUnseenQuietS = 10.0;

//! 2026-12-23 (user): the controllers still and nothing on them touched, but a hand on one of them: it must stay with the
//! controllers (the Windows Mixed Reality ones have no touch sensors, so holding one still looked like putting it down).
//! The hands are only seen once their mode began, so this ends the try: true when the hand is holding the controller.
//! A hand that became the device already does not count: it may work above a controller on the table.
//! 2026-12-27 (user, worn, #258): held still, Meta's tracking takes a controller's own trembling out (0.002 rad/s and one tilt: the figures of one on a
//! table), so the hands' mode is tried, the controller freezes, and in that mode it sends no motion that could end the try. The hand is seen every time,
//! 12 to 25 cm from it (its palm, not its grip). So one that stays beside a controller, as far from it as before (kBesideMovesM), holds it.
constexpr double kBesideS = 1.0, kBesideGapS = 0.5, kBesideMovesM = 0.03;
class HeldStill
{
	double since = 0, last = -10;
	double besideSince = 0, besideLast = -10, nearest = 0, furthest = 0;

	bool Beside(double now, bool handSeen, bool isDevice, double m)
	{
		if (isDevice || (handSeen && m > kNearControllerM) || now - besideLast > kBesideGapS)
			besideSince = 0;
		if (isDevice || !handSeen || m > kNearControllerM)
			return false;
		besideLast = now;
		nearest = besideSince ? fmin(nearest, m) : m;
		furthest = besideSince ? fmax(furthest, m) : m;
		if (!besideSince || furthest - nearest > kBesideMovesM)
			besideSince = now, nearest = furthest = m;
		return now - besideSince >= kBesideS;
	}

public:
	void Reset() { *this = HeldStill(); }
	bool Step(double now, bool handSeen, bool isDevice, double toControllerM)
	{
		if (Beside(now, handSeen, isDevice, toControllerM))
			return true;
		if (isDevice || (handSeen && toControllerM > kAtControllerM) || now - last > kHoldGapS)
			since = 0;
		if (isDevice || !handSeen || toControllerM > kAtControllerM)
			return false;
		last = now;
		if (since == 0)
			since = now;
		return now - since >= kHoldS;
	}
};

//! The headset is put on: its user reaches for the controllers, or shows their hands. 2026-12-27 (user, worn): "the controllers were there, I took one, it
//! flew off, they disappeared, then came back": lying still, they had been left for the hands 0.3 s after the headset was on, and the touch that took one
//! back made Meta's tracking start again, 0.7 to 2.2 s. So the controllers are what there is at first, live, and the hands wait this long.
constexpr double kPutOnS = 3.0;
class PutOn
{
	bool was = true;
	double at = -100;

public:
	//! True once each time it is put on
	bool Step(double now, bool worn)
	{
		const bool on = worn && !was;
		was = worn;
		if (on)
			at = now;
		return on;
	}
	bool Just(double now) const { return now - at < kPutOnS; }
};

//! When the hands may be tried again after a hand that held a controller ended a try. A hand that only rested beside one on the table looks the same, so
//! it is not over until a controller moves, as it was: 5 s later, then 10, 20 and at most every 40 (each try freezes the controllers for 2 s).
class Again
{
	double at = 0, wait = 5;

public:
	void Moved() { at = 0, wait = 5; }
	void Held(double now) { at = now + wait, wait = fmin(2 * wait, 40); }
	bool Due(double now)
	{
		if (!at || now < at)
			return false;
		at = 0;
		return true;
	}
};

//! A controller's motion over the last kWindowS: whether it lies somewhere or a hand holds it. 2026-12-23 (user: the
//! headset must not switch to the hands when nothing is touched but a hand is on a controller, the Windows Mixed Reality
//! ones having no touch sensors; and the controllers must not be switched off to look): the hands mode cannot be asked
//! first, so the controller's own IMU has to say it. A threshold on each sample (under 0.03 rad/s for 2 s until then) let a
//! controller held steady pass (~0.05 rad/s, not at every sample), and a table that shakes never pass. A hand is never
//! still: it trembles (6-12 Hz) and it does not keep one tilt. A table that shakes turns the controller as fast, but
//! brings it back to the same tilt. So the samples are averaged over kBinS (which takes out a fan's 30-100 Hz), and:
//! - the tilt (the up direction in the controller's frame, which a gyroscope's bias does not move) wandering over kWander
//!   is a hand;
//! - a tremor (RMS of the turn rate around its mean) with a tilt that wanders at all (kTremorWander) is one too;
//! - without a tilt (a controller Meta's cameras have not seen yet: only libossdk's turn rate), the tremor alone.
//! kTremorRms and kTremorWanderDeg are measured (worn, docs/hand-tracking.md). A Touch controller held still, nothing
//! touched: an RMS of 0.006-0.044 with a tilt of 0.02-1.09 degrees. One that lies: 0.002-0.003, whatever its tilt says (0.00-0.51:
//! the cameras correct it), so the tremor tells them apart and the tilt alone cannot. 0.015 until 2026-12-26, 0.008 that day (#258).
//! The others rest on synthetic signals.
constexpr double kBinS = 0.04;
constexpr double kWindowS = 2.0;
constexpr double kTremorRms = 0.0045;     //!< rad/s
constexpr double kTremorWanderDeg = 0.02; //!< with a tremor
constexpr double kNoTiltRms = 0.015;      //!< rad/s, without a tilt
constexpr double kWanderDeg = 0.6;        //!< alone
constexpr double kTurnMean = 0.1;         //!< rad/s: it turns steadily (a WMR gyroscope's bias left over is under 0.04)
constexpr double kNoTiltMean = 0.03;      //!< rad/s, the mean turn rate without a tilt

struct Stillness
{
	bool known = false;  //!< kWindowS of samples are there
	bool moving = false; //!< a hand, by the figures below
	double rms = 0;      //!< rad/s, the turn rate around its mean
	double mean = 0;     //!< rad/s, the mean turn (the rate's magnitude without a tilt)
	double wanderDeg = 0; //!< the tilt's furthest from its mean; 0 without a tilt
};

class Motion
{
	static constexpr int kBins = 64, kUsed = (int)(kWindowS / kBinS);
	struct Bin
	{
		int64_t id = -1;
		int n = 0, tilts = 0;
		double w[3] = {}, up[3] = {};
	} bin[kBins];

public:
	void Reset()
	{
		for (Bin &b : bin)
			b = Bin();
	}
	//! t: seconds; w: rad/s, any one frame; up: the world's up in the controller's frame, or null when not known
	void Add(double t, const double w[3], const double *up)
	{
		const int64_t id = (int64_t)floor(t / kBinS);
		Bin &b = bin[id % kBins];
		if (b.id != id)
			b = Bin(), b.id = id;
		b.n++;
		for (int k = 0; k < 3; k++)
			b.w[k] += w[k];
		if (up) {
			b.tilts++;
			for (int k = 0; k < 3; k++)
				b.up[k] += up[k];
		}
	}
	Stillness At(double now) const
	{
		Stillness s;
		const int64_t at = (int64_t)floor(now / kBinS);
		auto in = [&](const Bin &b) { return b.n && b.id > at - kUsed && b.id <= at + 2; };
		int n = 0, tilts = 0;
		int64_t first = at;
		double w[3] = {}, up[3] = {};
		for (const Bin &b : bin) {
			if (!in(b))
				continue;
			n++;
			first = b.id < first ? b.id : first;
			for (int k = 0; k < 3; k++)
				w[k] += b.w[k] / b.n;
			if (b.tilts) {
				tilts++;
				for (int k = 0; k < 3; k++)
					up[k] += b.up[k] / b.tilts;
			}
		}
		if (!n)
			return s;
		// a WMR controller at rest sends 20 samples a second: half of the bins is enough
		s.known = n >= kUsed / 2 && (at - first) * kBinS > 0.9 * kWindowS;
		for (int k = 0; k < 3; k++)
			w[k] /= n;
		s.mean = sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
		const double len = sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
		const bool tilt = tilts >= n / 2 && len > 0;
		double sq = 0;
		for (const Bin &b : bin) {
			if (!in(b))
				continue;
			for (int k = 0; k < 3; k++) {
				const double d = b.w[k] / b.n - w[k];
				sq += d * d;
			}
			if (tilt && b.tilts) {
				const double l = sqrt(b.up[0] * b.up[0] + b.up[1] * b.up[1] + b.up[2] * b.up[2]);
				const double c = l > 0 ? (b.up[0] * up[0] + b.up[1] * up[1] + b.up[2] * up[2]) / (l * len) : 1;
				const double a = acos(c > 1 ? 1 : c < -1 ? -1 : c) * 180 / 3.14159265358979323846;
				s.wanderDeg = a > s.wanderDeg ? a : s.wanderDeg;
			}
		}
		s.rms = sqrt(sq / n);
		s.moving = tilt ? s.mean > kTurnMean || s.wanderDeg > kWanderDeg ||
		                      (s.rms > kTremorRms && s.wanderDeg > kTremorWanderDeg)
		                : s.mean > kNoTiltMean || s.rms > kNoTiltRms;
		return s;
	}
};

//! Whether a hand may become the device. inUse: the hands are in use already, or were asked for from the quick menu: only a
//! hand right at a controller is left out then, it may work beside one on the table. nearM: from the controllers known to
//! lie where they were last seen; atM: from any controller's last place. otherNear: the other hand is near one.
inline bool MayTake(double atM, double nearM, bool otherNear, bool inUse)
{
	return atM > kAtControllerM && (inUse || (nearM > kNearControllerM && !otherNear));
}

//! How long a controller must have been quiet to count as put down. 2026-12-23 (user): at the start, one controller and one
//! hand. The controllers were in the hands, not moving, and had not been seen by the cameras yet: with no place known for
//! them, the hand that held one was taken as a hand.
//! Asleep, it says nothing, and that alone is no rest: Meta's tracking drops a controller that a hand holds out of the
//! cameras' sight as well. Worn, 2026-12-23: three switches to the hands 1.5 s after a controller turning at 0.1 to
//! 1.1 rad/s was lost. So asleepS holds for one that lay when it was last heard (or was never heard), kUnseenQuietS else.
inline double QuietNeeded(bool awake, bool placeKnown, bool lay, double awakeS, double asleepS)
{
	return awake ? (placeKnown ? awakeS : kUnseenQuietS) : lay ? asleepS : kUnseenQuietS;
}

//! Whether one controller is put down, for the switch to the hands: nothing on it for QuietNeeded, and, while it reports
//! its motion, a whole window that says it lies (the window holds the putting down itself for kWindowS, so the hands come
//! about that long after). awake false: it reports nothing (asleep, off, dead batteries). One never seen by the cameras
//! counts its quiet from its last motion too, and so does one asleep that libossdk still hears moving (sensedMoving).
class PutDown
{
	double since = 0;
	bool lay = true, wasAwake = false;

public:
	//! Back in use: whatever comes next, it was not lying
	void Reset() { since = 0, lay = false, wasAwake = false; }
	//! It lay still when it was last heard: where it was last seen is where it is
	bool Lay() const { return lay; }
	//! How long it has been quiet
	double For(double now) const { return since ? now - since : 0; }
	bool Step(double now, bool touched, bool awake, bool placeKnown, const Stillness &m, double awakeS,
	          double asleepS, bool sensedMoving = false)
	{
		if (awake || touched)
			lay = !touched && m.known && !m.moving;
		// lost while it moved: its quiet, which a hand's motion did not end, starts here
		if (touched || (awake ? !placeKnown && m.moving : sensedMoving || (wasAwake && !lay)))
			since = 0;
		else if (!since)
			since = now;
		wasAwake = awake;
		return since && now - since >= QuietNeeded(awake, placeKnown, lay, awakeS, asleepS) &&
		       (!awake || (m.known && !m.moving));
	}
};

//! A controller taken along during a try for the hands that a hand at a controller holds up: it is still the one shown, asleep and so
//! frozen where it was. 2026-12-26 (user, worn): a controller held still froze in place until it was touched, 7 s once. Only
//! while no hand is taken and one is seen beside a controller (user: "only when it is not to switch because the hands are at the
//! controllers"): else a touch or a button alone brings the controllers back (user, 2026-12-23). It has to be
//! heard still first (a rate that stopped at some value says nothing), then turn for kTakenS: a knock on the table is shorter.
constexpr double kTakenStill = 0.2, kTakenTurn = 0.5, kTakenS = 0.1; //!< rad/s, rad/s, s
class TakenAlong
{
	bool still = false;
	double since = 0;

public:
	void Reset() { still = false, since = 0; }
	bool Step(double now, bool heard, double turn, bool handTaken, bool handThere)
	{
		if (heard && turn < kTakenStill)
			still = true;
		if (!heard || !still || handTaken || !handThere || turn < kTakenTurn) {
			since = 0;
			return false;
		}
		if (!since)
			since = now;
		return now - since >= kTakenS;
	}
};

//! Whether a controller put down is still shown where it lies while the hands come: until either hand has been taken,
//! and not when the hands were asked for. The change is for both hands together. 2026-12-23 (user): one hand and one
//! controller at once at the start (the other controller stayed until its own hand was seen).
inline bool ShowPutDown(bool havePose, bool leftHandTaken, bool rightHandTaken, bool manual)
{
	return havePose && !leftHandTaken && !rightHandTaken && !manual;
}

//! Whether a controller is still drawn where it lies on the way back to the controllers, until the cameras have it again.
//! 2026-12-23 (user): "for a second I see the controllers frozen at their last known place": they are not to be seen
//! before they are back. The one exception never left: a try that a hand near the controllers ended, no hand having been
//! taken; nothing changed for the user, so nothing may blink. Moved or touched, it is no longer there.
inline bool ShowOnWayBack(bool havePose, bool endedByNearHand, bool handTaken, bool touchedOrMoved)
{
	return havePose && endedByNearHand && !handTaken && !touchedOrMoved;
}

} // namespace q1hand
