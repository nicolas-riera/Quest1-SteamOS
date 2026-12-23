// The floor's height from the room view's stereo depth, while no playspace is saved (chaperone_frame.cpp,
// docs/boundary.md "The floor found by the cameras"). Without SteamVR and without the driver: test_floor_height.cpp
// runs it on synthetic rooms, src/camtap/floor_eval.cpp on rendered camera pictures through the real stereo.
//
// Every measured (never filled) cell of the depth grid whose surface faces up goes into a histogram of heights, with the
// patch of ground it was seen over. The floor is the LOWEST level with a real extent, not the largest: a desk filling the
// view has something below it, or is too near the head, or has not been seen from enough sides. Waiting is cheap (the
// head stays at a standing height), a wrong floor is not, so the rules all lean towards "not yet".
#pragma once

#include "q1json.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <vector>

#ifndef M_PI /* not in strict C++ (MinGW with -std=c++17): the Windows CI */
#define M_PI 3.14159265358979323846
#endif

namespace floorheight
{
//! Whether chaperone_info.vrchap holds nothing a user saved: every universe as quest1-chaperone-default writes it (both
//! zero poses the identity, no bounds), or with the 1 x 1 m square "Clear playspace" leaves around the origin. A floor
//! height, a recenter or bounds: saved. Anything that can't be read as that is "saved": nothing may then be moved.
inline bool NothingSaved(const q1json::Json &root)
{
	const q1json::Json *list = root.Get("universes");
	if (!list || list->type != q1json::Json::Arr)
		return false;
	auto identity = [](const q1json::Json *pose) {
		if (!pose)
			return true;
		const q1json::Json *t = pose->Get("translation"), *yaw = pose->Get("yaw");
		double v[3] = {};
		if (t && !t->Numbers(v, 3))
			return false;
		for (double x : v)
			if (fabs(x) > 0.001)
				return false;
		return !yaw || (yaw->type == q1json::Json::Num && fabs(yaw->num) <= 0.001);
	};
	for (const q1json::Json &u : list->arr) {
		if (!identity(u.Get("standing")) || !identity(u.Get("seated")))
			return false;
		const q1json::Json *walls = u.Get("collision_bounds");
		if (!walls)
			continue;
		for (const q1json::Json &wall : walls->arr)
			for (const q1json::Json &corner : wall.arr) {
				double p[3];
				if (!corner.Numbers(p, 3) || fabs(fabs(p[0]) - 0.5) > 0.01 || fabs(fabs(p[2]) - 0.5) > 0.01)
					return false;
			}
	}
	return true;
}

//! When the driver may move its floor, and when it does. Nothing saved by the user (NothingSaved) and no room setup begun
//! since the driver started: a setup measures against the floor there is, and saves it.
struct Gate
{
	// 20 s until 2026-12-23: worn, the dashboard is up from the start to the end of a first setup, and 18 s after the floor
	// was found the room setup began, which shuts this
	static constexpr double kSmall = 0.1, kWaitS = 4;
	bool saved = true;       //!< until the file is read
	bool held = false;       //!< a room setup started
	unsigned generation = 0; //!< goes up when what was measured before no longer counts

	bool Open() const { return !saved && !held; }
	void Saved(bool is)
	{
		if (is != saved)
			saved = is, have_ = false, generation++;
	}
	//! the tracking's frame changed
	void Stale() { have_ = false, generation++; }
	void RoomSetup() { held = true, Stale(); }
	//! offset: what the driver's vertical offset should become
	//! guess: from a floor hardly seen yet (Result::guess): the search goes on
	void Decide(double offset, double now, bool guess = false)
	{
		if (Open())
			offset_ = offset, since_ = now, have_ = true, guess_ = guess;
	}
	//! True once, when the decided offset is to be used now. A move of more than a few centimetres waits for the
	//! dashboard to be closed or the headset to be off, kWaitS at most: its panels stay where they are in the room,
	//! so they are seen to jump by as much.
	bool Take(double current, bool dashboard, bool worn, double now, double &offset, bool *guess = nullptr)
	{
		if (!have_ || !Open() || (dashboard && worn && fabs(offset_ - current) >= kSmall && now - since_ < kWaitS))
			return false;
		offset = offset_, have_ = false;
		if (guess)
			*guess = guess_;
		return true;
	}

private:
	double offset_ = 0, since_ = 0;
	bool have_ = false, guess_ = false;
};

//! The height of the tracking's origin above the raw floor (baseY) once a carry-over ends (chaperone_anchor.h): Meta's frame
//! is used as is again, `carried` being that height during the carry. With a saved playspace it goes back to the one the
//! playspace was measured against. Without one there is nothing to go back to: baseY was measured in the engine's first,
//! temporary frame, whose origin is elsewhere (at the head's height for one, on the floor for the other), and the head
//! went up or down by the difference when the first map was saved, some 45 s into a first start.
inline double BaseAfterCarry(bool saved, double base, double carried) { return saved ? base : carried; }

//! The standing height a head is put at while no floor is seen: baseY, the height of the tracking's origin above the raw
//! floor, follows a worn head until it is held up and still, then stays. First start, 2026-12-23: the height was taken
//! from the very first pose, the headset not on the head yet (the "worn" test was the panels' flag alone, and the 6 s of
//! following were used up by that first call's time step): a floor as much too low as the head rose afterwards.
class StandingHeight
{
public:
	//! Every head pose. worn: really on a head (the proximity sensor) with its position tracked. headY: the head in the
	//! tracking's frame. True when baseY was set.
	bool Update(bool worn, double headY, double eyeHeight, double now, double &baseY)
	{
		const double dt = now - at_;
		at_ = now;
		if (done_)
			return false;
		if (!worn) {
			since_ = 0; // put down before it settled: taken again at the next put-on
			return false;
		}
		const double to = eyeHeight - headY;
		if (since_ == 0) {
			since_ = stillSince_ = now, low_ = high_ = headY, baseY = to;
			return true;
		}
		low_ = std::min(low_, headY), high_ = std::max(high_, headY);
		if (high_ - low_ > kStillM)
			stillSince_ = now, low_ = high_ = headY;
		baseY += (to - baseY) * (1 - exp(-std::min(std::max(dt, 0.0), 0.5) / kFollowS));
		done_ = (now - since_ >= kMinS && now - stillSince_ >= kStillS) || now - since_ >= kMaxS;
		return true;
	}
	bool Placed() const { return since_ != 0; }
	//! the height in use is another one now (a floor seen): nothing is followed any more
	void Stop() { done_ = true; }

private:
	static constexpr double kFollowS = 0.5, kStillM = 0.05, kStillS = 2, kMinS = 4, kMaxS = 30;
	double at_ = 0, since_ = 0, stillSince_ = 0, low_ = 0, high_ = 0;
	bool done_ = false;
};

// The head above the floor: from someone sitting on the ground to a tall person standing on their toes
constexpr double kMinHead = 0.65, kMaxHead = 2.15;
// From this up, only the floor is that far below a head (beds, seats and tables are 0.4 m and more: a standing user
// sees them at less); below it, the same height is a seated user's floor or a standing user's table
constexpr double kStandingHead = 1.35;
// Ground seen, in 0.2 m squares, and the sides of the head (of 8) it was seen on
constexpr int kStandingCells = 20, kStandingSectors = 3; // 0.8 m2
constexpr int kSeatedCells = 60, kSeatedSectors = 5;     // 2.4 m2 (a 1.6 x 0.8 desk reads as 2), and all around: not only in front
constexpr int kStandingViews = 12, kSeatedViews = 60;    //!< updates with the head elsewhere than at the last one
// The height of someone on a chair, a sofa or a bed (its eyes are 1.05 to 1.3 m up), with nothing at all seen under: less
// of it is enough. A worn first start (2026-12-23): 0.9 m2 on 4 sides after a minute, 1.15 m under the head, nothing
// under it, and still "too little of it": the head stayed at a standing height, the floor half a metre too low. A desk is
// nearer to a standing head than this; a bed is as far, but then the floor beside it shows under it.
constexpr double kChairHead = 1.0;
constexpr int kChairCells = 20, kChairSectors = 4, kChairViews = 30;
// A first guess, used while the search goes on. Worn, 2026-12-23: after 20 s the floor was there, 1.8 m2 of it 1.15 m under
// the head and nothing below, but on 2 sides; it took 171 s of looking around until it was decided (1.30 m), the head at a
// standing height all that time. Put a little under what is seen: too low is hardly felt, too high is.
constexpr int kGuessSectors = 2, kGuessViews = 14, kGuesses = 4;
constexpr double kGuessUnder = 0.1, kGuessAgain = 0.12; //!< another one when the level seen moved by more
constexpr double kRefineBy = 0.15; //!< a floor this much lower than the decided one corrects it, once
constexpr int kRefineViews = 300;  //!< looked for this long after the decision, then nothing is done any more

//! Why there is no floor yet (chaperone_frame.cpp writes it in the log)
struct Why
{
	enum Reason { kFewViews, kNoLevel, kHeadHeight, kSomethingBelow, kTooSmall, kFewSides, kSeatedViews, kNoPeak, kAgreeing, kFound };
	Reason reason = kFewViews;
	int views = 0, sides = 0;
	double area = 0, head = 0, below = 0; //!< of the best level: square metres, head above it, points under it / on it
	const char *Text() const
	{
		static const char *const text[] = {"too few views, the head still", "no level wide enough", "the head too near or too far above it",
		                                   "something seen under it", "too little of it seen", "seen on too few sides",
		                                   "too few views to call it a floor this near the head",
		                                   "no height stands out (noise, or a floor hardly seen)", "not the same for long enough", "found"};
		return text[reason];
	}
};

struct Result
{
	double y = 0;    //!< the floor, in the frame of the poses given
	double head = 0; //!< the highest the head was above it
	double area = 0; //!< square metres of it seen
	int views = 0;
	bool refined = false;
	bool guess = false; //!< not decided yet: y is kGuessUnder under what is seen
};

class Finder
{
public:
	//! Forgets everything, its memory too.
	void Reset() { *this = Finder(); }
	//! Nothing more will be decided (decided and past the time for a second look, or refined)
	bool Done() const { return done_; }
	const Why &LastWhy() const { return why_; }

	//! One depth update. pose: row-major 3x4, device (x right, y up, -z forward) -> a gravity-aligned frame. grid:
	//! Cols(), Rows(), Direction(i) (unit, device frame), Depth(i) (metres along it), Fresh(i) (measured now), Known(i)
	//! (measured now or before, not made up).
	//! True when a floor was decided, corrected or, before that, guessed (out.guess): out says where.
	template <class Grid>
	bool Add(const double pose[12], const Grid &grid, Result &out)
	{
		if (done_)
			return false;
		const double head[3] = {pose[3], pose[7], pose[11]};
		const double look[3] = {-pose[2], -pose[6], -pose[10]};
		// a head that has not moved sees the same again, wrong matches included: that is no agreement
		if (views_) {
			const double d[3] = {head[0] - lastHead_[0], head[1] - lastHead_[1], head[2] - lastHead_[2]};
			if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < 0.04 * 0.04 &&
			    look[0] * lastLook_[0] + look[1] * lastLook_[1] + look[2] * lastLook_[2] > cos(6 * M_PI / 180))
				return false;
		} else {
			memcpy(origin_, head, sizeof(origin_));
			top_ = head[1];
			hits_.assign((size_t)kBins * kSide * kSide, 0);
		}
		memcpy(lastHead_, head, sizeof(head)), memcpy(lastLook_, look, sizeof(look));
		views_++;
		top_ = std::max(top_, head[1]);
		Collect(pose, grid);
		if (decided_ && views_ > decidedAt_ + kRefineViews)
			return Stop();
		return Decide(out);
	}

private:
	static constexpr double kBin = 0.03, kBelow = 2.9, kCell = 0.2;
	static constexpr int kBins = 116, kSide = 32; // heights from 2.9 m under the first head to 0.6 over it; 6.4 m of ground
	static constexpr double kReadsFar = 0.01; //!< of the head's height above the floor
	static constexpr int kHalf = 2;               //!< a level is 2 * kHalf + 1 bins, 15 cm: a rug and the floor are one

	bool Stop()
	{
		done_ = true;
		hits_ = std::vector<uint8_t>(), points_ = std::vector<float>(), ok_ = std::vector<uint8_t>();
		return false;
	}

	template <class Grid>
	void Collect(const double pose[12], const Grid &grid)
	{
		const int C = grid.Cols(), R = grid.Rows(), n = C * R;
		points_.assign((size_t)n * 3, 0), ok_.assign(n, 0);
		// only what this update measured counts; what an earlier one did tells which way the surface around it faces. In an
		// evening's light a tenth of the cells or less are measured at a time (119 of 3072, worn, 2026-12-23), few of them
		// neighbours
		for (int i = 0; i < n; i++) {
			if (!grid.Known(i))
				continue;
			const float z = grid.Depth(i);
			if (!(z > 0.3f && z < 3.5f)) // farther, a disparity step is a hand's breadth
				continue;
			const double *d = grid.Direction(i);
			for (int r = 0; r < 3; r++)
				points_[i * 3 + r] = (float)(pose[r * 4] * d[0] * z + pose[r * 4 + 1] * d[1] * z + pose[r * 4 + 2] * d[2] * z + pose[r * 4 + 3]);
			ok_[i] = grid.Fresh(i) ? 2 : 1;
		}
		// the surface through a cell, from the cells two away each way (one side is enough at an edge)
		auto tangent = [&](int i, int back, int ahead, float t[3]) {
			const float *p = &points_[i * 3], z = grid.Depth(i);
			auto same = [&](int k) { return k >= 0 && ok_[k] && fabsf(grid.Depth(k) - z) < 0.3f * z; };
			const float *a = same(back) ? &points_[back * 3] : p, *b = same(ahead) ? &points_[ahead * 3] : p;
			for (int k = 0; k < 3; k++)
				t[k] = b[k] - a[k];
			return a != b;
		};
		for (int row = 0; row < R; row++)
			for (int col = 0; col < C; col++) {
				const int i = row * C + col;
				if (ok_[i] != 2)
					continue;
				const float *p = &points_[i * 3];
				if (p[1] > lastHead_[1] - 0.35)
					continue;
				float u[3], v[3];
				if (!tangent(i, row >= 2 ? i - 2 * C : -1, row + 2 < R ? i + 2 * C : -1, u) ||
				    !tangent(i, col >= 2 ? i - 2 : -1, col + 2 < C ? i + 2 : -1, v))
					continue;
				const float nx = u[1] * v[2] - u[2] * v[1], ny = u[2] * v[0] - u[0] * v[2], nz = u[0] * v[1] - u[1] * v[0];
				if (!(ny * ny > 0.67f * (nx * nx + ny * ny + nz * nz))) // within 35 degrees of level
					continue;
				const int bin = (int)floor((p[1] - (origin_[1] - kBelow)) / kBin);
				const int gx = (int)floor((p[0] - origin_[0]) / kCell) + kSide / 2, gz = (int)floor((p[2] - origin_[2]) / kCell) + kSide / 2;
				if (bin < 0 || bin >= kBins || gx < 0 || gx >= kSide || gz < 0 || gz >= kSide)
					continue;
				uint8_t &h = hits_[((size_t)bin * kSide + gz) * kSide + gx];
				h += h < 255;
				count_[bin]++, sum_[bin] += p[1];
				const double az = atan2(p[0] - lastHead_[0], -(p[2] - lastHead_[2]));
				sectors_[bin][(int)floor((az + M_PI) / (M_PI / 4)) & 7]++;
			}
	}

	uint32_t Points(int bin) const
	{
		uint32_t n = 0;
		for (int b = std::max(0, bin - kHalf); b <= std::min(kBins - 1, bin + kHalf); b++)
			n += count_[b];
		return n;
	}
	//! Squares of ground with at least 3 points at this level
	int Cells(int bin) const
	{
		uint16_t sum[kSide * kSide] = {};
		for (int b = std::max(0, bin - kHalf); b <= std::min(kBins - 1, bin + kHalf); b++)
			if (count_[b])
				for (int k = 0; k < kSide * kSide; k++)
					sum[k] += hits_[(size_t)b * kSide * kSide + k];
		int n = 0;
		for (uint16_t s : sum)
			n += s >= 3;
		return n;
	}

	bool Decide(Result &out)
	{
		why_ = Why();
		why_.views = views_;
		if (views_ < kStandingViews)
			return false;
		// every level's extent, then the lowest that has one
		int cells[kBins] = {};
		for (int b = 0; b < kBins; b++)
			if (Points(b) >= 3 * kStandingCells)
				cells[b] = Cells(b);
		const double deepest = top_ - kMaxHead;
		auto height = [&](int bin) { return origin_[1] - kBelow + (bin + 0.5) * kBin; };
		int level = -1;
		for (int b = 0; b < kBins && level < 0; b++) {
			if (cells[b] < kStandingCells || height(b) < deepest)
				continue;
			// its densest part: the lowest window that passes is only the noise under it. Climbed until nothing 9 cm
			// further up is denser: with a real stereo's noise, after some hundreds of views, 0.8 m2 of the tail showed
			// 20 cm and more under the floor, and the floor was taken there (27 cm too low) or refused for good
			int best = b;
			for (bool climbing = true; climbing;) {
				climbing = false;
				const int from = best;
				for (int k = from + 1; k <= std::min(kBins - 1, from + 3); k++)
					if (Points(k) > Points(best))
						best = k, climbing = true;
			}
			// little ground next to much more higher up: a reflection in a glossy floor, or wrong matches
			const int most = *std::max_element(cells + best, cells + kBins);
			if (cells[best] * 10 < most * 3 && Below(best + 2 * kHalf + 1, deepest) * 10 < Points(best) * 10)
				b = best + 2 * kHalf;
			else
				level = best;
		}
		if (level < 0) {
			why_.reason = Why::kNoLevel;
			why_.area = *std::max_element(cells, cells + kBins) * kCell * kCell;
			return Unsettle();
		}
		double sum = 0;
		uint32_t n = 0, sides[8] = {};
		for (int b = std::max(0, level - kHalf); b <= std::min(kBins - 1, level + kHalf); b++) {
			sum += sum_[b], n += count_[b];
			for (int k = 0; k < 8; k++)
				sides[k] += sectors_[b][k];
		}
		// the depth reads far: 2.5 to 3.9 cm under the floor for a head 1.55 m above it (floor_eval, 2026-12-23). Only 1 cm
		// and a half of it is taken back: a floor a little low is not felt, one too high is
		const double raw = sum / n, y = raw + kReadsFar * (top_ - raw), head = top_ - y;
		const bool standing = head >= kStandingHead;
		int seen = 0;
		for (int k = 0; k < 8; k++)
			seen += sides[k] > std::max(10u, n / 30); // a few stray points are no side
		// something seen under it (25 cm and more: nearer is the noise of the level itself): the floor is down there
		const uint32_t under = Below(level - kHalf - 6, deepest);
		why_.area = cells[level] * kCell * kCell, why_.head = head, why_.sides = seen, why_.below = (double)under / n;
		const bool chair = !standing && head >= kChairHead && under <= n / 200;
		why_.reason = head < kMinHead || head > kMaxHead ? Why::kHeadHeight
		              : under > std::max(30u, n / 12)    ? Why::kSomethingBelow
		              : cells[level] < (standing ? kStandingCells : chair ? kChairCells : kSeatedCells) ? Why::kTooSmall
		              : seen < (standing ? kStandingSectors : chair ? kChairSectors : kSeatedSectors)   ? Why::kFewSides
		              : views_ < (standing ? kStandingViews : chair ? kChairViews : kSeatedViews)       ? Why::kSeatedViews
		                                                                          : Why::kAgreeing;
		// a floor is a peak: a quarter of a metre over and under it there is far less. Where walls' and furniture's noisy
		// points are all there is (a floor hardly measured), every height has as much: 20 cm over the floor was taken
		if (why_.reason == Why::kAgreeing && std::max(Points(level - 8), Points(level + 8)) * 5 > Points(level) * 3)
			why_.reason = Why::kNoPeak;
		if (why_.reason != Why::kAgreeing) {
			agreed_ = 0;
			return !decided_ && Guess(y, n, level, cells[level], seen, under, out);
		}
		// and the same for a few updates in a row
		if (!agreed_ || fabs(y - candidate_) > 0.05)
			agreed_ = 0, candidate_ = y;
		if (++agreed_ < 6)
			return false;
		why_.reason = Why::kFound;
		if (decided_) {
			if (!(y < floor_ - kRefineBy) || cells[level] * 2 < decidedCells_)
				return false;
		}
		out.y = y, out.head = head, out.area = cells[level] * kCell * kCell, out.views = views_, out.refined = decided_, out.guess = false;
		floor_ = y, decidedAt_ = views_, decidedCells_ = cells[level];
		if (decided_)
			Stop();
		decided_ = true;
		return true;
	}

	bool Unsettle() { return agreed_ = guessAgreed_ = 0, false; }

	//! A level that is no floor yet for want of ground, sides or views alone, as far under the head as a floor is
	bool Guess(double y, uint32_t n, int level, int cells, int seen, uint32_t under, Result &out)
	{
		const double head = top_ - y;
		if (guesses_ >= kGuesses || views_ < kGuessViews - 5 || cells < kStandingCells || seen < kGuessSectors || head < kChairHead ||
		    head > kMaxHead || under > n / 200 || std::max(Points(level - 8), Points(level + 8)) * 5 > n * 3)
			return guessAgreed_ = 0, false;
		if (!guessAgreed_ || fabs(y - guessCandidate_) > 0.05)
			guessAgreed_ = 0, guessCandidate_ = y;
		if (++guessAgreed_ < 6 || (guesses_ && fabs(y - guessed_) < kGuessAgain))
			return false;
		guesses_++, guessed_ = y;
		out = Result();
		out.y = y - kGuessUnder, out.head = head + kGuessUnder, out.area = cells * kCell * kCell, out.views = views_, out.guess = true;
		return true;
	}

	//! Points under a bin, down to the deepest a floor could be (a ceiling mirrored in the floor is deeper)
	uint32_t Below(int bin, double deepest) const
	{
		uint32_t n = 0;
		for (int b = 0; b < std::min(bin, kBins); b++)
			if (origin_[1] - kBelow + (b + 0.5) * kBin >= deepest - 0.15)
				n += count_[b];
		return n;
	}

	std::vector<uint8_t> hits_; //!< [bin][z][x]: points over that square of ground
	std::vector<float> points_;
	std::vector<uint8_t> ok_;
	uint32_t count_[kBins] = {};
	float sum_[kBins] = {};
	uint32_t sectors_[kBins][8] = {}; //!< and where they were, from the head
	double origin_[3] = {0, 0, 0}, lastHead_[3] = {0, 0, 0}, lastLook_[3] = {0, 0, 0}, top_ = 0;
	double candidate_ = 0, floor_ = 0, guessCandidate_ = 0, guessed_ = 0;
	Why why_;
	int guessAgreed_ = 0, guesses_ = 0;
	int views_ = 0, agreed_ = 0, decidedAt_ = 0, decidedCells_ = 0;
	bool decided_ = false, done_ = false;
};
} // namespace floorheight
