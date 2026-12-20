// wmr_replay: runs the WMR optical tracking (src/steamvr-quest1/wmr_track.h, wmr_fusion.h) again on a recording made
// with wmr-record.patch (/tmp/quest1-wmr-rec.txt: no image, blobs and IMU samples only), the way driver_quest1's
// OpticalLoop does, and says how well it followed each controller: frame sets found, by a search, the losses and how
// long they lasted, the fixes the position filter refused; and by the LEDs' pulse (L lines; wmr-pulse-sweep.patch cycles
// it), how many of the LEDs expected the fixes explained and how bright and large their blobs were. For tuning the
// tracking on the PC with real data.
//
// Build: g++ -std=c++17 -O2 -I../../src/steamvr-quest1 -o wmr_replay wmr_replay.cpp
// Run: wmr_replay REC.txt [-v] [--track-frac F] [--track-frac0 F] [--track-min N] [--acq-frac F] [--acq-min N]
//      [--search-frac F]
//      [--imu-shift MS] [--rot-weight W] [--tilt-rate K] [--orient FILE] [--vis FILE] [--diag FILE]
// (-v: one line per frame set and hand, with "jumps" of 4 cm or more between frame sets counted at the end; the next
// six override the tracking's acceptance, Params::trackMinSeenFracPredicted, trackMinSeenFrac, trackMinInliers,
// minSeenFrac, minInliers and searchLikelyFrac, for tuning; --imu-shift moves the IMU samples' times by MS milliseconds (the controller's clock against the cameras');
// --rot-weight sets Params::trackTiltWeight and trackYawWeight; --tilt-rate Tracker::tiltLearnRate (0: no tilt taught
// by the LEDs); --orient writes, per fix of 8 LEDs or more, the LEDs' own orientation against the IMU's; --vis, every LED
// a fix (or a failed tracked try) puts in a camera's image: its angle, matched or not, the nearest blob; --diag, each
// failed tracked try searched for from scratch, against the prediction)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "wmr_fusion.h"
#include "wmr_constellation.h"
#include "wmr_track.h"

using namespace q1opt;

//! the tracker replayed: the driver's (thaytan's constellation tracker, wmr_constellation.h) or, with --old, the one
//! before it (wmr_track.h)
struct Trk
{
	Tracker *a;
	ConstellationTracker *b;
	HybridTracker *c;
	int Step(std::vector<View> &v, const HandInput in[2], int64_t t, const std::vector<Avoid> &av)
	{
		return c ? c->Step(v, in, t, av) : b ? b->Step(v, in, t, av) : a->Step(v, in, t, av);
	}
	const HandFix &Fix(int h) const { return c ? c->Fix(h) : b ? b->Fix(h) : a->Fix(h); }
	const Result &LastTry(int h) const { return c ? c->LastTry(h) : b ? b->LastTry(h) : a->LastTry(h); }
	bool LastTryTracked(int h) const { return c ? c->LastTryTracked(h) : b ? b->LastTryTracked(h) : a->LastTryTracked(h); }
	bool Heading(int h, double &hd) const { return c ? c->Heading(h, hd) : b ? b->Heading(h, hd) : a->Heading(h, hd); }
	const M3 &TiltCorrection(int h) const
	{
		return c ? c->TiltCorrection(h) : b ? b->TiltCorrection(h) : a->TiltCorrection(h);
	}
};

struct ImuLine
{
	int hand;
	int64_t t;
	Quat q;
	V3 acc, gyro;
};

struct Frame
{
	int64_t cap = 0;
	M3 hr;
	V3 ht;
	std::vector<std::pair<int, Blob>> blobs;
	std::vector<V3> touch;
	int live[2] = {-1, -1}; //!< the driver's own result (R lines): found or not
	int pulse[2] = {-1, -1}; //!< the LEDs' pulse the driver had asked for (L lines)
};

struct PulseStats
{
	int fixes = 0, tries = 0, blobs = 0, saturated = 0;
	double frac = 0, peak = 0, area = 0, rms = 0;
};

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: wmr_replay REC.txt [-v] [--track-frac F] [--track-frac0 F] [--track-min N] [--acq-frac F] [--acq-min N] "
		                "[--search-frac F] [--imu-shift MS] [--rot-weight W] [--tilt-rate K] [--orient FILE] [--vis FILE] [--diag FILE] "
		                "[--old | --constellation] [--led-mm MM] [--match-px PX] [--no-weights] [--prior M]\n");
		return 2;
	}
	bool verbose = false, noAcc = false;
	int mode = 2; // 0 --old, 1 --constellation, 2 the driver's (HybridTracker)
	double ledMm = -1, priorM = -1, matchPx = -1;
	bool noWeights = false;
	int parts = -1;
	double reach = -1;
	bool noRescue = false;
	FILE *orient = nullptr; // --orient FILE: per fix, the optical orientation against the IMU's
	int orientTried = 0, orientBad = 0;
	FILE *diag = nullptr; // --diag FILE: a tracked try that failed, searched for from scratch: what the prediction missed
	FILE *vis = nullptr; // --vis FILE: per fix, each LED in a camera's image: facing, matched, nearest blob
	double searchFrac = -1, frac = -1, frac0 = -1, minIn = -1, acqFrac = -1, acqMin = -1, imuShiftMs = 0, rotWeight = -1, tiltRate = -1;
	for (int i = 2; i < argc; i++) {
		if (!strcmp(argv[i], "-v"))
			verbose = true;
		else if (!strcmp(argv[i], "--track-frac") && i + 1 < argc) // tuning: Params::trackMinSeenFracPredicted
			frac = atof(argv[++i]);
		else if (!strcmp(argv[i], "--track-frac0") && i + 1 < argc) // tuning: Params::trackMinSeenFrac
			frac0 = atof(argv[++i]);
		else if (!strcmp(argv[i], "--search-frac") && i + 1 < argc) // tuning: Params::searchLikelyFrac (99: none)
			searchFrac = atof(argv[++i]);
		else if (!strcmp(argv[i], "--track-min") && i + 1 < argc) // tuning: Params::trackMinInliers
			minIn = atof(argv[++i]);
		else if (!strcmp(argv[i], "--acq-frac") && i + 1 < argc) // tuning: Params::minSeenFrac (a search)
			acqFrac = atof(argv[++i]);
		else if (!strcmp(argv[i], "--acq-min") && i + 1 < argc) // tuning: Params::minInliers (a search)
			acqMin = atof(argv[++i]);
		else if (!strcmp(argv[i], "--old")) // the tracker before thaytan's (wmr_track.h)
			mode = 0;
		else if (!strcmp(argv[i], "--constellation")) // thaytan's alone (wmr_constellation.h)
			mode = 1;
		else if (!strcmp(argv[i], "--led-mm") && i + 1 < argc) // tuning: ConstellationTracker::ledRadiusMm
			ledMm = atof(argv[++i]);
		else if (!strcmp(argv[i], "--match-px") && i + 1 < argc) // tuning: ConstellationTracker::minMatchPx
			matchPx = atof(argv[++i]);
		else if (!strcmp(argv[i], "--no-weights")) // tuning: ConstellationTracker::weighVisibility
			noWeights = true;
		else if (!strcmp(argv[i], "--prior") && i + 1 < argc) // tuning: ConstellationTracker::priorPosM (rot: x 300 deg/m)
			priorM = atof(argv[++i]);
		else if (!strcmp(argv[i], "--parts") && i + 1 < argc) // tuning: HybridTracker::parts
			parts = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--no-rescue")) // tuning: Tracker::rescueSearch
			noRescue = true;
		else if (!strcmp(argv[i], "--reach") && i + 1 < argc) // tuning: Tracker::reachM
			reach = atof(argv[++i]);
		else if (!strcmp(argv[i], "--no-acc")) // the position filter without the IMU's acceleration
			noAcc = true;
		else if (!strcmp(argv[i], "--imu-shift") && i + 1 < argc)
			imuShiftMs = atof(argv[++i]);
		else if (!strcmp(argv[i], "--orient") && i + 1 < argc)
			orient = fopen(argv[++i], "w");
		else if (!strcmp(argv[i], "--diag") && i + 1 < argc)
			diag = fopen(argv[++i], "w");
		else if (!strcmp(argv[i], "--vis") && i + 1 < argc)
			vis = fopen(argv[++i], "w");
		else if (!strcmp(argv[i], "--rot-weight") && i + 1 < argc)
			rotWeight = atof(argv[++i]);
		else if (!strcmp(argv[i], "--tilt-rate") && i + 1 < argc)
			tiltRate = atof(argv[++i]);
	}
	FILE *f = fopen(argv[1], "r");
	if (!f) {
		perror(argv[1]);
		return 1;
	}
	Camera cams[4];
	bool camOk[4] = {};
	std::vector<Led> leds[2];
	std::vector<ImuLine> imu;
	std::vector<Frame> frames;
	char line[1024];
	while (fgets(line, sizeof(line), f)) {
		const char *p = line + 2;
		switch (line[0]) {
		case 'C': {
			int id, w, h;
			double v[25];
			if (sscanf(p, "%d %lf %lf %lf %d %d %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf",
			           &id, &v[0], &v[1], &v[2], &w, &h, &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9], &v[10], &v[11],
			           &v[12], &v[13], &v[14], &v[15], &v[16], &v[17], &v[18], &v[19], &v[20], &v[21], &v[22]) != 26 ||
			    id < 0 || id > 3)
				break;
			Camera &c = cams[id];
			c.f = v[0], c.cx = v[1], c.cy = v[2], c.w = w, c.h = h;
			for (int i = 0; i < 6; i++)
				c.k[i] = v[3 + i];
			c.p[0] = v[9], c.p[1] = v[10];
			for (int i = 0; i < 9; i++)
				c.R.m[i / 3][i % 3] = v[11 + i];
			c.t = V3(v[20], v[21], v[22]);
			camOk[id] = true;
			break;
		}
		case 'D': {
			int h;
			size_t i;
			double v[6];
			if (sscanf(p, "%d %zu %lf %lf %lf %lf %lf %lf", &h, &i, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 8 && h >= 0 &&
			    h < 2 && i < 64) {
				if (leds[h].size() <= i)
					leds[h].resize(i + 1);
				leds[h][i].pos = V3(v[0], v[1], v[2]);
				leds[h][i].normal = V3(v[3], v[4], v[5]).Unit();
			}
			break;
		}
		case 'I': {
			ImuLine m;
			long long t;
			double g[3];
			if (sscanf(p, "%d %lld %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf", &m.hand, &t, &m.q.w, &m.q.x, &m.q.y, &m.q.z,
			           &m.acc.x, &m.acc.y, &m.acc.z, &g[0], &g[1], &g[2]) == 12 && m.hand >= 0 && m.hand < 2) {
				m.t = t + (int64_t)(imuShiftMs * 1e6);
				if (noAcc)
					m.acc = V3();
				m.gyro = V3(g[0], g[1], g[2]);
				imu.push_back(m);
			}
			break;
		}
		case 'F': {
			Frame fr;
			long long t;
			double v[12];
			if (sscanf(p, "%lld %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf", &t, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5],
			           &v[6], &v[7], &v[8], &v[9], &v[10], &v[11]) == 13) {
				fr.cap = t;
				for (int i = 0; i < 9; i++)
					fr.hr.m[i / 3][i % 3] = v[i];
				fr.ht = V3(v[9], v[10], v[11]);
				frames.push_back(fr);
			}
			break;
		}
		case 'B': {
			unsigned cam;
			Blob b;
			if (!frames.empty() &&
			    sscanf(p, "%u %lf %lf %d %d %lf", &cam, &b.x, &b.y, &b.area, &b.peak, &b.sum) == 6 && cam < 4)
				frames.back().blobs.push_back({(int)cam, b});
			break;
		}
		case 'T': {
			V3 t;
			if (!frames.empty() && sscanf(p, "%lf %lf %lf", &t.x, &t.y, &t.z) == 3)
				frames.back().touch.push_back(t);
			break;
		}
		case 'L': {
			// "L hand adj pulse"; recordings before 2026-12-19 had the dither before the pulse
			int h, adj, a, b;
			const int n = frames.empty() ? 0 : sscanf(p, "%d %d %d %d", &h, &adj, &a, &b);
			if ((n == 3 || n == 4) && h >= 0 && h < 2)
				frames.back().pulse[h] = n == 4 ? b : a;
			break;
		}
		case 'R': {
			int h, ok;
			if (!frames.empty() && sscanf(p, "%d %d", &h, &ok) == 2 && h >= 0 && h < 2)
				frames.back().live[h] = ok;
			break;
		}
		}
	}
	fclose(f);
	std::sort(imu.begin(), imu.end(), [](const ImuLine &a, const ImuLine &b) { return a.t < b.t; });
	printf("%zu frame sets, %zu IMU samples, LEDs %zu / %zu, cameras %d%d%d%d\n", frames.size(), imu.size(), leds[0].size(),
	       leds[1].size(), camOk[0], camOk[1], camOk[2], camOk[3]);

	Tracker oldAlone;
	ConstellationTracker cstAlone;
	HybridTracker hyb;
	Tracker &old = mode == 2 ? hyb.old : oldAlone;
	ConstellationTracker &cst = mode == 2 ? hyb.cst : cstAlone;
	if (ledMm > 0)
		cst.ledRadiusMm = ledMm;
	if (matchPx >= 0)
		cst.minMatchPx = matchPx;
	cst.weighVisibility = !noWeights;
	if (priorM > 0)
		cst.priorPosM = priorM, cst.priorRotRad = priorM * 300 * M_PI / 180;
	if (parts >= 0)
		hyb.parts = parts;
	if (reach > 0)
		old.reachM = reach;
	old.rescueSearch = !noRescue;
	Trk tracker{mode == 0 ? &old : nullptr, mode == 1 ? &cst : nullptr, mode == 2 ? &hyb : nullptr};
	if (frac >= 0)
		old.prm.trackMinSeenFracPredicted = frac;
	if (searchFrac >= 0)
		old.prm.searchLikelyFrac = searchFrac;
	if (frac0 >= 0)
		old.prm.trackMinSeenFrac = frac0;
	if (minIn >= 0)
		old.prm.trackMinInliers = (int)minIn;
	if (acqFrac >= 0)
		old.prm.minSeenFrac = acqFrac;
	if (acqMin >= 0)
		old.prm.minInliers = (int)acqMin;
	if (tiltRate >= 0)
		old.tiltLearnRate = tiltRate;
	if (rotWeight >= 0)
		old.prm.trackTiltWeight = old.prm.trackYawWeight = rotWeight;
	HandFilter filt[2];
	StillDetector still[2];
	V3 lastFixP[2];
	int64_t lastFixNs[2] = {};
	size_t next = 0;
	int found[2] = {}, searched[2] = {}, refused[2] = {}, liveFound[2] = {}, considered[2] = {}, jumps[2] = {}, far[2] = {}, same[2] = {};
	std::vector<double> innov[2]; // metres between the filter's prediction and a fix of 8 LEDs or more
	int64_t lostSince[2] = {-1, -1};
	std::map<int, int> lossHist[2]; // loss length in frame sets (bucketed) -> count
	int lossFrames[2] = {};
	std::map<int, PulseStats> byPulse[2]; // pulse (to 10) -> what the fixes saw
	for (const Frame &fr : frames) {
		// the IMU samples up to a few ms after the capture, as the driver would have them by the time the frame arrives
		while (next < imu.size() && imu[next].t <= fr.cap + 20000000) {
			const ImuLine &m = imu[next++];
			double hd = 0;
			tracker.Heading(m.hand, hd);
			filt[m.hand].Imu(m.t, m.q, m.acc, hd);
			still[m.hand].Sample(m.t, m.gyro, m.acc);
		}
		std::vector<View> views;
		for (int c = 0; c < 4; c++) {
			if (!camOk[c])
				continue;
			View v;
			v.centre = fr.ht + fr.hr * cams[c].t;
			v.worldFromCam = fr.hr * cams[c].R;
			v.cam = &cams[c];
			v.f = cams[c].f;
			for (const auto &b : fr.blobs)
				if (b.first == c) {
					v.blobs.push_back(b.second);
					v.rays.push_back(v.worldFromCam * cams[c].Unproject(b.second.x, b.second.y));
				}
			views.push_back(v);
		}
		HandInput in[2];
		for (int h = 0; h < 2; h++) {
			if (leds[h].size() < 4 || !filt[h].OrientationAt(fr.cap, in[h].imu))
				continue;
			in[h].connected = true;
			in[h].leds = leds[h];
			V3 v;
			in[h].havePred = fr.cap - filt[h].LastFix() < 500000000 && filt[h].At(fr.cap, in[h].predP, v, &in[h].predSigma);
			if (still[h].Resting()) { // as the driver (wmr.cpp, HandState::At)
				in[h].noSearch = true;
				if (!in[h].havePred && lastFixNs[h] && lastFixNs[h] >= still[h].LastMotion() - 300000000)
					in[h].havePred = true, in[h].predP = lastFixP[h], in[h].predSigma = 0.01;
			}
		}
		std::vector<Avoid> avoid;
		for (const V3 &t : fr.touch)
			avoid.push_back(Avoid{t, 0.15});
		tracker.Step(views, in, fr.cap, avoid);
		// --diag: "t hand found dPos(mm) dRot(deg) dTilt dYaw inliers likely predSigma(mm) |w|": the search's pose against
		// the prediction (the filter's position, the IMU's orientation with the heading and tilt taught)
		if (diag)
			for (int h = 0; h < 2; h++) {
				const HandFix &fx = tracker.Fix(h);
				if (!in[h].connected || (fx.valid && fx.captureNs == fr.cap) || !tracker.LastTryTracked(h) || !in[h].havePred)
					continue;
				std::vector<View> mine = views;
				for (View &v : mine)
					for (int &o : v.owner)
						o = o == h ? -1 : o;
				double hd = 0;
				tracker.Heading(h, hd);
				const M3 imuC = tracker.TiltCorrection(h) * in[h].imu;
				const Result a = Acquire(imuC, leds[h], mine, old.prm);
				const M3 pr = RotY(hd) * imuC;
				const ImuLine *best = nullptr;
				for (size_t k = next; k-- > 0;) {
					if (imu[k].hand != h)
						continue;
					if (!best || llabs(imu[k].t - fr.cap) < llabs(best->t - fr.cap))
						best = &imu[k];
					if (imu[k].t < fr.cap - 30000000)
						break;
				}
				fprintf(diag, "%.3f %d %d %.1f %.2f %.2f %.2f %d %.1f %.1f %.2f\n", (fr.cap - frames[0].cap) * 1e-9, h, a.ok,
				        (a.pose.p - in[h].predP).Norm() * 1e3, AngleBetween(a.pose.R, pr) * 180 / M_PI,
				        TiltBetween(a.pose.R, pr) * 180 / M_PI, fabs(YawBetween(a.pose.R, pr)) * 180 / M_PI, a.inliers,
				        a.likely, in[h].predSigma * 1e3, best ? best->gyro.Norm() : -1.0);
			}
		// --vis: for a fix of 8 LEDs or more, every LED its pose puts in a camera's image (facing it or not): "hand view
		// cos matched nearestPx metres" (cos: the LED's normal against the direction to the camera; nearestPx: the
		// nearest blob not the other hand's)
		if (vis)
			for (int h = 0; h < 2; h++) {
				const HandFix &fx = tracker.Fix(h);
				const Result &r = tracker.LastTry(h);
				// a fix of 8 LEDs or more (kind 0), or a tracked try that failed with a pose (kind 1)
				const bool fixed = fx.valid && fx.captureNs == fr.cap && fx.inliers >= 8;
				const bool failed = !(fx.valid && fx.captureNs == fr.cap) && tracker.LastTryTracked(h) && r.inliers >= 3;
				if (!in[h].connected || (!fixed && !failed))
					continue;
				const Pose &pose = fixed ? fx.pose : r.pose;
				for (size_t v = 0; v < views.size(); v++) {
					const View &vw = views[v];
					for (size_t i = 0; i < leds[h].size(); i++) {
						V3 x, dir;
						Facing(pose, leds[h][i], vw.centre, -2, x, dir);
						const V3 to = vw.centre - x;
						const double c = (pose.R * leds[h][i].normal).Dot(to) / to.Norm();
						double px, py;
						if (c <= 0 || !vw.cam->Project(vw.worldFromCam.T() * dir, px, py))
							continue;
						bool matched = false;
						for (const Match &m : r.matches)
							matched |= m.view == (int)v && m.led == (int)i;
						double near = 99;
						for (size_t b = 0; b < vw.rays.size(); b++)
							if (vw.owner[b] < 0 || vw.owner[b] == h)
								near = std::min(near, RayAngle(dir, vw.rays[b]) * vw.f);
						fprintf(vis, "%d %zu %.3f %d %.2f %.3f %d\n", h, v, c, matched, near, to.Norm(), fixed ? 0 : 1);
					}
				}
			}
		// --orient: for a fix with many LEDs, the orientation fitted from the LEDs alone (no IMU prior) against the IMU's
		// with the fix's heading: "t hand inliers rms e.x e.y e.z w.x w.y w.z |lin_acc|" (e: the small rotation from the
		// IMU's to the optical, world axes, radians; w: the IMU's angular velocity at the capture, world axes)
		if (orient)
			for (int h = 0; h < 2; h++) {
				const HandFix &fx = tracker.Fix(h);
				if (!in[h].connected || !fx.valid || fx.captureNs != fr.cap || fx.inliers < 8)
					continue;
				orientTried++;
				Params free = old.prm;
				free.tiltWeight = free.yawWeight = 0;
				free.maxTilt = free.maxYaw = 10;
				std::vector<View> mine = views; // the fix's own blobs back in play (Take marked them as this hand's)
				for (View &v : mine)
					for (int &o : v.owner)
						o = o == h ? -1 : o;
				const Result r = Fit(fx.pose, leds[h], mine, in[h].imu, free, free.acquirePx, true);
				if (r.inliers < 8 || r.rmsPx > 1.0) {
					orientBad += 1;
					continue;
				}
				const M3 imuW = RotY(fx.heading) * tracker.TiltCorrection(h) * in[h].imu;
				const M3 E = r.pose.R * imuW.T();
				const V3 e(0.5 * (E.m[2][1] - E.m[1][2]), 0.5 * (E.m[0][2] - E.m[2][0]), 0.5 * (E.m[1][0] - E.m[0][1]));
				const ImuLine *best = nullptr;
				for (size_t k = next; k-- > 0;) { // the sample nearest the capture
					if (imu[k].hand != h)
						continue;
					if (!best || llabs(imu[k].t - fr.cap) < llabs(best->t - fr.cap))
						best = &imu[k];
					if (imu[k].t < fr.cap - 30000000)
						break;
				}
				if (!best)
					continue;
				const V3 w = imuW * best->gyro;
				fprintf(orient, "%.4f %d %d %.2f %.5f %.5f %.5f %.4f %.4f %.4f %.3f\n", (fr.cap - frames[0].cap) * 1e-9, h,
				        r.inliers, r.rmsPx, e.x, e.y, e.z, w.x, w.y, w.z, best->acc.Norm());
			}
		for (int h = 0; h < 2; h++) {
			if (!in[h].connected)
				continue;
			considered[h]++;
			liveFound[h] += fr.live[h] == 1;
			const HandFix &fx = tracker.Fix(h);
			bool now = fx.valid && fx.captureNs == fr.cap;
			bool refusedNow = false;
			if (now && fx.inliers >= 8) { // the prediction at the capture against a good fix
				V3 pp, pv;
				double ps;
				if (filt[h].At(fr.cap, pp, pv, &ps) && fr.cap - filt[h].LastFix() < 200000000)
					innov[h].push_back((pp - fx.pose.p).Norm());
			}
			if (now) {
				const double sigma = std::max(0.0015, fx.rmsPx * fx.distance / 191 * 2 / sqrt(std::max(1, fx.inliers - 2)));
				if (!filt[h].Correct(fr.cap, fx.pose.p, sigma, fx.searched))
					now = false, refused[h]++, refusedNow = true;
				else {
					// a fix 4 cm or more from the one a frame set before: a wrong pose (one of them)
					if (lastFixNs[h] && fr.cap - lastFixNs[h] < 50000000 && (fx.pose.p - lastFixP[h]).Norm() > 0.04)
						jumps[h]++;
					lastFixP[h] = fx.pose.p, lastFixNs[h] = fr.cap;
					// out of an arm's reach of the head, or where the other controller is: a wrong pose
					if ((fx.pose.p - fr.ht).Norm() > 1.0)
						far[h]++;
					const HandFix &o = tracker.Fix(1 - h);
					if (o.valid && o.captureNs == fr.cap && (o.pose.p - fx.pose.p).Norm() < 0.06)
						same[h]++;
				}
			}
			if (fr.pulse[h] >= 0 && tracker.LastTryTracked(h)) {
				PulseStats &ps = byPulse[h][fr.pulse[h] / 10 * 10];
				ps.tries++;
				if (now) {
					const Result &r = tracker.LastTry(h);
					ps.fixes++;
					ps.frac += r.expected ? (double)r.inliers / r.expected : 0;
					ps.rms += r.rmsPx;
					for (const Match &m : r.matches) {
						const Blob &b = views[m.view].blobs[m.blob];
						ps.blobs++, ps.peak += b.peak, ps.area += b.area, ps.saturated += b.peak >= 255;
					}
				}
			}
			if (now) {
				found[h]++;
				searched[h] += fx.searched;
				if (lostSince[h] >= 0) {
					const int n = (int)((fr.cap - lostSince[h] + 16666666) / 33333333);
					lossHist[h][n <= 1 ? 1 : n <= 3 ? 3 : n <= 10 ? 10 : n <= 30 ? 30 : 1000]++;
					lossFrames[h] += n;
				}
				lostSince[h] = -1;
			} else if (lostSince[h] < 0) {
				lostSince[h] = fr.cap;
			}
			if (verbose) {
				const Result &r = tracker.LastTry(h);
				printf("%.3f %s %s %s %d/%d %.2fpx tilt %.1f yaw %.1f pred %d sigma %.1fmm p %.3f %.3f %.3f fit %s\n",
				       (fr.cap - frames[0].cap) * 1e-9, h ? "R" : "L", now ? "found" : "lost ",
				       tracker.LastTryTracked(h) ? "track " : "search", r.inliers, r.expected, r.rmsPx,
				       r.tiltErr * 180 / M_PI, r.yawErr * 180 / M_PI, in[h].havePred, in[h].predSigma * 1e3, fx.pose.p.x,
				       fx.pose.p.y, fx.pose.p.z, refusedNow ? "refused" : r.ok ? "ok" : "bad");
				if (!r.inliers) { // per camera: the blobs, and the nearest one to the prediction (px)
					printf("   blobs");
					for (size_t v = 0; v < views.size(); v++) {
						double near = 999;
						if (in[h].havePred)
							for (size_t b = 0; b < views[v].rays.size(); b++)
								if (views[v].owner[b] != 1 - h)
									near = std::min(near, RayAngle((in[h].predP - views[v].centre).Unit(), views[v].rays[b]) *
									                          views[v].f);
						printf(" %zu(%.0fpx)", views[v].blobs.size(), near);
					}
					printf("\n");
				}
				if (r.inliers) { // per camera: LEDs explained / expected, blobs in the image
					printf("   cams");
					for (size_t v = 0; v < views.size(); v++) {
						int m = 0;
						for (const Match &mm : r.matches)
							m += mm.view == (int)v;
						std::vector<View> one{views[v]};
						printf(" %d/%d(%zu)", m, Expected(r.pose, leds[h], one, old.prm.facingExpected), views[v].blobs.size());
					}
					printf("\n");
				}
			}
		}
	}
	for (int h = 0; h < 2; h++) {
		if (!considered[h])
			continue;
		printf("%s: found in %d of %d frame sets (%d by a search, %d refused by the IMU, %d jumps over 4 cm, %d over 1 m "
		       "from the head, %d on the other controller); the driver live: %d\n",
		       h ? "right" : "left", found[h], considered[h], searched[h], refused[h], jumps[h], far[h], same[h],
		       liveFound[h]);
		if (!innov[h].empty()) {
			std::vector<double> v = innov[h];
			std::sort(v.begin(), v.end());
			printf("  the prediction against fixes of 8 LEDs or more (%zu): median %.1f mm, 90 %% %.1f, 99 %% %.1f\n", v.size(),
			       v[v.size() / 2] * 1e3, v[v.size() * 9 / 10] * 1e3, v[v.size() * 99 / 100] * 1e3);
		}
		printf("  losses (frame sets): 1: %d, 2-3: %d, 4-10: %d, 11-30: %d, more: %d (%d frame sets lost in them)\n",
		       lossHist[h][1], lossHist[h][3], lossHist[h][10], lossHist[h][30], lossHist[h][1000], lossFrames[h]);
		for (const auto &kv : byPulse[h]) {
			const PulseStats &ps = kv.second;
			if (!ps.fixes)
				continue;
			printf("  pulse %3d: tracked %d of %d, LEDs explained %.0f%% of expected, %.2f px; matched blobs: peak %.0f, "
			       "area %.1f px, %.0f%% saturated\n",
			       kv.first, ps.fixes, ps.tries, 100 * ps.frac / ps.fixes, ps.rms / ps.fixes, ps.peak / std::max(1, ps.blobs),
			       ps.area / std::max(1, ps.blobs), 100.0 * ps.saturated / std::max(1, ps.blobs));
		}
	}
	if (vis)
		fclose(vis);
	if (diag)
		fclose(diag);
	if (mode != 1)
		printf("failed tracked tries found by a search at once: %d\n", old.rescues);
	if (mode == 2)
		printf("recovered by thaytan's labelled blobs: %d (%d from the labels in every camera); fixes replaced by the labels' "
		       "pose: %d\n", hyb.recovered, hyb.fromLabels, hyb.overridden);
	if (orient) {
		fclose(orient);
		printf("orientation: %d fixes of 8 LEDs or more, %d without a good free fit\n", orientTried, orientBad);
	}
	return 0;
}
