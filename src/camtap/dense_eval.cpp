// Offline evaluation of StereoDense (../steamvr-quest1/stereo_dense.cpp) against the old StereoDepth plane sweep.
//
//   synth [scene=0] [noise=2] [contrast=1]  rendered scenes through the factory calibration, exact ground truth
//   seq                                     moving head, temporal fusion on/off
//   live [noise contrast every top-each-time turn]  the driver's loop with a moving hand: misplacement in degrees
//   real <ring file> [slot=0]               frames from a copy of the camera ring (kept in build/, never committed)
//   bench [n=200]                           timing of the rigs on synthetic frames
//
// Calibration: QUEST1_CAMERA_CALIB (a copy of camera_calibration_v2.json). Prints numbers; with DENSE_OUT=<dir> it also
// writes PGM/PPM images of the rectified view and the disparity.
// Build (WSL, native x86 or aarch64): see build_test.sh.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include "../steamvr-quest1/quest1_camera_ring.h"
#include "../steamvr-quest1/roomview_mesh.h"
#include "../steamvr-quest1/stereo_dense.h"
#include "../steamvr-quest1/stereo_depth.h"
#include "camcalib.h"
#include "synth_scene.h"

static double NowMs()
{
	timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

// ---- camera helpers -------------------------------------------------------------------------------------------------

static StereoDepth::ProjectFn Projector(const CamModel &c)
{
	return [c](const double p[3], double &px, double &py) {
		double q[3] = {p[0] - c.t[0], p[1] - c.t[1], p[2] - c.t[2]}, d[3];
		for (int i = 0; i < 3; i++)
			d[i] = c.R[0][i] * q[0] + c.R[1][i] * q[1] + c.R[2][i] * q[2];
		return c.Project(d, px, py);
	};
}

// ---- evaluation ----------------------------------------------------------------------------------------------------

struct Metrics
{
	int gtCells = 0, measured = 0, good = 0, all = 0, allGood = 0;
	std::vector<double> relErr, allErr;
	void Print(const char *name) const
	{
		auto pct = [](std::vector<double> v, double q) {
			if (v.empty())
				return 0.0;
			std::sort(v.begin(), v.end());
			return v[std::min(v.size() - 1, (size_t)(q * v.size()))];
		};
		printf("  %-26s cells with GT %4d | measured %4d (%.0f%%): good %.0f%%, rel.err median %.1f%% p90 %.1f%% | all cells good %.0f%% median %.1f%% p90 %.1f%%\n",
		       name, gtCells, measured, gtCells ? 100.0 * measured / gtCells : 0.0, measured ? 100.0 * good / measured : 0.0,
		       100 * pct(relErr, 0.5), 100 * pct(relErr, 0.9), gtCells ? 100.0 * allGood / gtCells : 0.0, 100 * pct(allErr, 0.5),
		       100 * pct(allErr, 0.9));
	}
};

template <class GridT>
static void Score(Metrics &m, const Scene &sc, const Pose &pose, const GridT &g, int cells, std::function<bool(int)> measured)
{
	V3 o = pose.t;
	for (int i = 0; i < cells; i++) {
		const double *d = g.Direction(i);
		Hit h = sc.Cast(o, pose.Rot({d[0], d[1], d[2]}));
		if (h.obj < 0 || h.t < 0.3 || h.t > 6)
			continue;
		m.gtCells++;
		double rel = fabs(g.Depth(i) - h.t) / h.t;
		bool good = rel < 0.10;
		m.all++, m.allGood += good, m.allErr.push_back(rel);
		if (measured(i))
			m.measured++, m.good += good, m.relErr.push_back(rel);
	}
}

struct Rigs
{
	std::vector<CamModel> cams;
	StereoDenseRig bottom, top;
	bool haveTop = false;
	StereoDense grid;
	StereoDepth old;
	Rigs() : cams(4) {}
	bool Init(bool useTop)
	{
		for (int i = 0; i < 4; i++)
			cams[i].id = i;
		LoadCalibration(cams);
		for (auto &c : cams)
			if (!c.calibrated) {
				fprintf(stderr, "camera %d not calibrated (set QUEST1_CAMERA_CALIB)\n", c.id);
				return false;
			}
		StereoDenseRig::Params bp;
		if (!ConfigureRig(bottom, 0, 2, bp))
			return false;
		if (useTop) {
			StereoDenseRig::Params tp;
			tp.rectW = 96;
			haveTop = ConfigureRig(top, 1, 3, tp);
		}
		StereoDense::Params gp;
		grid.Configure(gp);
		grid.AddRig(&bottom);
		if (haveTop)
			grid.AddRig(&top);
		StereoDepth::Params op;
		return old.Configure(op, Projector(cams[0]), Projector(cams[2]), cams[0].w, cams[0].h);
	}
	bool ConfigureRig(StereoDenseRig &r, int l, int rr, const StereoDenseRig::Params &p)
	{
		if (cams[l].t[0] > cams[rr].t[0])
			std::swap(l, rr);
		const CamModel &a = cams[l], &b = cams[rr];
		double va[3] = {a.R[0][2], a.R[1][2], a.R[2][2]}, vb[3] = {b.R[0][2], b.R[1][2], b.R[2][2]};
		double v[3] = {va[0] + vb[0], va[1] + vb[1], va[2] + vb[2]};
		bool ok = r.Configure(p, Projector(a), Projector(b), a.t, b.t, v, a.w, a.h);
		fprintf(stderr, "rig %d/%d: %s baseline %.3f D %d\n", l, rr, ok ? "ok" : "FAILED", r.Baseline(), r.MaxDisparity());
		return ok;
	}
};

// the synthetic floor (world y = -1.5) as a plane in the device frame: n . p + d = 0
static void FloorPlane(const Pose &pose, double plane[4])
{
	plane[0] = pose.R[3], plane[1] = pose.R[4], plane[2] = pose.R[5], plane[3] = pose.t.y + 1.5;
}

static void WritePGM(const char *dir, const char *name, const uint8_t *d, int w, int h)
{
	if (!dir)
		return;
	std::string p = std::string(dir) + "/" + name + ".pgm";
	FILE *f = fopen(p.c_str(), "wb");
	if (!f)
		return;
	fprintf(f, "P5\n%d %d\n255\n", w, h);
	fwrite(d, 1, (size_t)w * h, f);
	fclose(f);
}
static void WriteDisp(const char *dir, const char *name, const StereoDenseRig &r)
{
	if (!dir)
		return;
	int W = r.Width(), H = r.Height();
	std::vector<uint8_t> rgb((size_t)W * H * 3);
	for (int i = 0; i < W * H; i++) {
		uint16_t dq = r.Disparity()[i];
		uint8_t g = r.RectifiedLeft()[i];
		if (!dq) {
			rgb[i * 3] = rgb[i * 3 + 1] = rgb[i * 3 + 2] = g / 2;
			continue;
		}
		double t = std::min(1.0, dq / 16.0 / std::max(1, r.MaxDisparity()));
		rgb[i * 3] = (uint8_t)(255 * std::min(1.0, 2 * t)), rgb[i * 3 + 1] = (uint8_t)(255 * (1 - fabs(2 * t - 1))),
		rgb[i * 3 + 2] = (uint8_t)(255 * std::max(0.0, 1 - 2 * t));
	}
	std::string p = std::string(dir) + "/" + name + "_disp.ppm";
	FILE *f = fopen(p.c_str(), "wb");
	if (!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", W, H);
	fwrite(rgb.data(), 1, rgb.size(), f);
	fclose(f);
	WritePGM(dir, (std::string(name) + "_rectL").c_str(), r.RectifiedLeft(), W, H);
	WritePGM(dir, (std::string(name) + "_rectR").c_str(), r.RectifiedRight(), W, H);
}

static void DiscardPrintRig(const char *tag, const StereoDenseRig &r)
{
	const StereoDenseRig::Stats &s = r.LastStats();
	printf("  %s: inside %d, matched %d (%.0f%% of inside), ms: rectify %.2f match %.2f filter %.2f\n", tag, s.pixels, s.matched,
	       s.pixels ? 100.0 * s.matched / s.pixels : 0.0, s.msRectify, s.msMatch, s.msFilter);
}

static int RunSynth(int sceneId, double noise, double contrast)
{
	Rigs R;
	if (!R.Init(true))
		return 1;
	const char *out = getenv("DENSE_OUT");
	Scene sc;
	sc.contrast = contrast;
	Rng rng;
	Pose pose;
	pose.t = {0, 0, 0};
	if (sceneId == 1)
		pose = YawPose(35, {0.3, -0.1, 0.2});
	std::vector<uint8_t> img[4];
	for (int i = 0; i < 4; i++)
		RenderCam(sc, R.cams[i], pose, noise, i == 2 || i == 3 ? 0.92 : 1.0, img[i], rng);
	if (out)
		for (int i = 0; i < 4; i++)
			WritePGM(out, ("cam" + std::to_string(i)).c_str(), img[i].data(), 640, 480);
	R.bottom.Compute(img[0].data(), img[2].data(), 640);
	R.top.Compute(img[1].data(), img[3].data(), 640);
	R.grid.SetPose(nullptr);
	double plane[4];
	FloorPlane(pose, plane);
	if (getenv("DENSE_FLOOR"))
		R.grid.SetFloor(plane);
	R.grid.Update();
	R.old.Compute(img[0].data(), img[2].data(), 640);
	printf("synthetic scene %d, noise %.1f, contrast %.2f\n", sceneId, noise, contrast);
	DiscardPrintRig("bottom rig", R.bottom);
	DiscardPrintRig("top rig   ", R.top);
	Metrics mo, mn, mb;
	Score(mo, sc, pose, R.old, R.old.Cols() * R.old.Rows(), [&](int i) { return R.old.Confidence(i) > 0; });
	Score(mn, sc, pose, R.grid, R.grid.Cols() * R.grid.Rows(), [&](int i) { return R.grid.CellSource(i) == StereoDense::kMeasured || R.grid.CellSource(i) == StereoDense::kFused; });
	mo.Print("old plane sweep (32x24)");
	mn.Print("dense, both rigs (64x48)");
	// bottom rig alone for comparison
	{
		StereoDense g1;
		StereoDense::Params gp;
		g1.Configure(gp);
		g1.AddRig(&R.bottom);
		if (getenv("DENSE_FLOOR"))
			g1.SetFloor(plane);
		g1.Update();
		Score(mb, sc, pose, g1, g1.Cols() * g1.Rows(), [&](int i) { return g1.CellSource(i) == StereoDense::kMeasured; });
		mb.Print("dense, bottom rig only");
	}
	WriteDisp(out, "bottom", R.bottom);
	WriteDisp(out, "top", R.top);
	return 0;
}

static int RunStill(double noise, double contrast, int frames)
{
	// the head still, fresh sensor noise each frame (a headset on a desk): how much the grid moves from frame to frame
	// (relative change of the depth of a cell), over all cells and over the cells measured or fused in both frames
	Rigs R;
	if (!R.Init(true))
		return 1;
	Scene sc;
	sc.contrast = contrast;
	Rng rng;
	StereoDense g;
	StereoDense::Params gp;
	g.Configure(gp);
	g.AddRig(&R.bottom), g.AddRig(&R.top);
	Pose pose = YawPose(10, {0, 0, 0});
	double m[12];
	pose.M34(m);
	std::vector<uint8_t> img[4];
	std::vector<float> prev, ch, chm;
	std::vector<uint8_t> prevMeas;
	Metrics mm;
	int cells = g.Cols() * g.Rows();
	double sumAll = 0, sumM = 0;
	long nAll = 0, nM = 0, over5 = 0, over5m = 0;
	for (int f = 0; f < frames; f++) {
		for (int i = 0; i < 4; i++)
			RenderCam(sc, R.cams[i], pose, noise, i == 2 || i == 3 ? 0.92 : 1.0, img[i], rng);
		const bool alt = getenv("DENSE_ALT") != nullptr; // the rigs take turns, as the driver does by default
		if (!alt || f % 2 == 0)
			R.bottom.Compute(img[0].data(), img[2].data(), 640);
		if (!alt || f % 2 == 1)
			R.top.Compute(img[1].data(), img[3].data(), 640);
		g.SetRigFresh(0, !alt || f % 2 == 0), g.SetRigFresh(1, !alt || f % 2 == 1);
		g.SetPose(f % 100 == 99 ? nullptr : m); // pose supplied
		g.Update();
		std::vector<uint8_t> meas(cells);
		for (int i = 0; i < cells; i++)
			meas[i] = g.CellSource(i) == StereoDense::kMeasured || g.CellSource(i) == StereoDense::kFused;
		if (f >= 10 && !prev.empty()) {
			for (int i = 0; i < cells; i++) {
				double c = fabs(g.Depth(i) / prev[i] - 1.0);
				sumAll += c, nAll++, over5 += c > 0.05;
				if (meas[i] && prevMeas[i])
					sumM += c, nM++, over5m += c > 0.05, chm.push_back((float)c);
				ch.push_back((float)c);
			}
		}
		if (f >= 10)
			Score(mm, sc, pose, g, cells, [&](int i) { return meas[i] != 0; });
		prev.resize(cells);
		for (int i = 0; i < cells; i++)
			prev[i] = g.Depth(i);
		prevMeas = meas;
	}
	std::sort(ch.begin(), ch.end()), std::sort(chm.begin(), chm.end());
	printf("still head, noise %.1f contrast %.2f, %d frames\n", noise, contrast, frames);
	printf("  frame-to-frame depth change, all cells: mean %.2f %%  p90 %.2f %%  >5%%: %.1f %%\n", 100 * sumAll / std::max(1L, nAll),
	       ch.empty() ? 0.0 : 100.0 * ch[ch.size() * 9 / 10], 100.0 * over5 / std::max(1L, nAll));
	printf("  measured/fused cells:                    mean %.2f %%  p90 %.2f %%  >5%%: %.1f %%\n", 100 * sumM / std::max(1L, nM),
	       chm.empty() ? 0.0 : 100.0 * chm[chm.size() * 9 / 10], 100.0 * over5m / std::max(1L, nM));
	mm.Print("  accuracy of measured/fused cells");
	return 0;
}

static int RunSeq(double noise, double contrast)
{
	Rigs R;
	if (!R.Init(true))
		return 1;
	Scene sc;
	sc.contrast = contrast;
	Rng rng;
	StereoDense fused, plain;
	StereoDense::Params gp;
	if (getenv("DENSE_MAXAGE"))
		gp.maxAge = atoi(getenv("DENSE_MAXAGE"));
	if (getenv("DENSE_GATE"))
		gp.fuseGate = atof(getenv("DENSE_GATE"));
	if (getenv("DENSE_PNOISE"))
		gp.processNoise = atof(getenv("DENSE_PNOISE"));
	fused.Configure(gp), plain.Configure(gp);
	fused.AddRig(&R.bottom), fused.AddRig(&R.top), plain.AddRig(&R.bottom), plain.AddRig(&R.top);
	Metrics mf, mp, m1f, m1p;
	Metrics mfm, mff; // fused run: measured-only cells, fused (carried or filtered) cells
	std::vector<uint8_t> img[4];
	for (int f = 0; f < 45; f++) {
		// 1.5 s at 30 Hz: the head moves 0.4 m/s sideways and turns 25 deg/s
		double t = f / 30.0;
		Pose pose = YawPose(25 * t, {0.4 * t, 0.02 * sin(6 * t), -0.2 * t});
		for (int i = 0; i < 4; i++)
			RenderCam(sc, R.cams[i], pose, noise, i == 2 || i == 3 ? 0.92 : 1.0, img[i], rng);
		R.bottom.Compute(img[0].data(), img[2].data(), 640);
		R.top.Compute(img[1].data(), img[3].data(), 640);
		double m[12];
		pose.M34(m);
		fused.SetPose(m);
		plain.SetPose(nullptr);
		if (getenv("DENSE_FLOOR")) {
			double plane[4];
			FloorPlane(pose, plane);
			fused.SetFloor(plane), plain.SetFloor(plane);
		}
		fused.Update();
		plain.Update();
		if (f >= 20) {
			auto ms = [&](const StereoDense &g, int i) { return g.CellSource(i) == StereoDense::kMeasured || g.CellSource(i) == StereoDense::kFused; };
			Score(mf, sc, pose, fused, fused.Cols() * fused.Rows(), [&](int i) { return ms(fused, i); });
			Score(mp, sc, pose, plain, plain.Cols() * plain.Rows(), [&](int i) { return ms(plain, i); });
			Score(mfm, sc, pose, fused, fused.Cols() * fused.Rows(), [&](int i) { return fused.CellSource(i) == StereoDense::kMeasured; });
			Score(mff, sc, pose, fused, fused.Cols() * fused.Rows(), [&](int i) { return fused.CellSource(i) == StereoDense::kFused; });
		}
	}
	printf("sequence (frames 20..44 of a moving head)\n");
	mp.Print("dense, per frame");
	mf.Print("dense + temporal fusion");
	mfm.Print("  of which fresh only");
	mff.Print("  of which fused/carried");
	return 0;
}

// What a wearer sees of a depth error: the picture of a point is drawn for an eye ~6 cm from the camera that took it, so a
// wrong depth puts it 0.06 |1/d - 1/truth| rad away from its place.
static double ParallaxDeg(double d, double truth) { return 0.06 * fabs(1 / d - 1 / truth) * 180 / M_PI; }

// The driver's loop (camera.cpp): camera frames at 30 Hz, a new depth every `every` of them, the top pair every other time, a
// hand that sweeps in front of the head, stops, and leaves. Scored on what is drawn: the roomview mesh's vertices
// (roomview_mesh.h) read the grid as the driver does, and every degree of the view is compared with the truth through the
// triangles, a flat one counting less than a textured one (a wrong depth only shows where there is something to see).
static int RunLive(double noise, double contrast, int every, bool topEachTime, double turnDegPerS)
{
	Rigs R;
	if (!R.Init(true))
		return 1;
	Scene sc;
	sc.contrast = contrast, sc.hand = true;
	Rng rng;
	StereoDense g;
	StereoDense::Params gp;
	g.Configure(gp);
	g.AddRig(&R.bottom), g.AddRig(&R.top);
	const RoomviewMeshLayout mesh;
	const int cells = g.Cols() * g.Rows(), W = mesh.Segments() + 1;
	std::vector<uint8_t> img[4];
	std::vector<float> grid(cells), inv(mesh.Vertices());
	struct Score
	{
		std::vector<std::pair<double, double>> v; // error, weight
		void Print(const char *name)
		{
			std::sort(v.begin(), v.end());
			double sum = 0, w = 0, over = 0, p90 = 0, c = 0;
			for (auto &q : v)
				sum += q.first * q.second, w += q.second, over += q.first > 0.5 ? q.second : 0;
			for (auto &q : v)
				if ((c += q.second) > 0.9 * w) {
					p90 = q.first;
					break;
				}
			printf("  %-16s mean %.2f deg  p90 %.2f  over 0.5 deg: %.0f %%\n", name, sum / std::max(1e-9, w), p90, 100 * over / std::max(1e-9, w));
		}
	} all, edges, hand;
	double ms = 0;
	int updates = 0;
	for (int f = 0; f < 105; f++) {
		const double t = f / 30.0;
		// 0-1 s in from the right at 0.9 m/s, 1-1.7 s still, then out again
		const double x = t < 1 ? 0.85 - 0.9 * t : t < 1.7 ? -0.05 : -0.05 + 0.9 * (t - 1.7);
		const Pose pose = YawPose(turnDegPerS * (t - 1.5), {0, 0, 0});
		sc.handPos = {x, -0.12, -0.45};
		if (f % every == 0) {
			for (int i = 0; i < 4; i++)
				RenderCam(sc, R.cams[i], pose, noise, i == 2 || i == 3 ? 0.92 : 1.0, img[i], rng);
			const double t0 = NowMs();
			const bool top = topEachTime || updates % 2 == 0;
			R.bottom.Compute(img[0].data(), img[2].data(), 640);
			if (top)
				R.top.Compute(img[1].data(), img[3].data(), 640);
			g.SetRigFresh(1, top);
			double m[12];
			pose.M34(m);
			g.SetPose(m);
			g.Update(every / 30.0);
			ms += NowMs() - t0, updates++;
		}
		if (f < 12 || f % 6)
			continue;
		for (int i = 0; i < cells; i++)
			grid[i] = g.Depth(i);
		for (size_t i = 0; i < inv.size(); i++) {
			const float th = mesh.theta[i / W], ph = mesh.phi[i % W];
			const double az = atan2(sin(th) * cos(ph), -sin(th) * sin(ph)) * 180 / M_PI, el = 90 - th * 180 / M_PI;
			const double gx = (az - gp.azMinDeg) / (gp.azMaxDeg - gp.azMinDeg) * gp.cols - 0.5;
			const double gy = (gp.elMaxDeg - el) / (gp.elMaxDeg - gp.elMinDeg) * gp.rows - 0.5;
			inv[i] = 1 / q1cam_depth_at(grid.data(), gp.cols, gp.rows, (float)gx, (float)gy);
		}
		for (double el = -50; el <= 50; el += 1)
			for (double az = -55; az <= 55; az += 1) {
				auto dir = [&](double da, double de) -> V3 {
					const double a = (az + da) * M_PI / 180, e = (el + de) * M_PI / 180;
					return {sin(a) * cos(e), sin(e), -cos(a) * cos(e)};
				};
				const Hit h = sc.Cast(pose.t, pose.Rot(dir(0, 0)));
				if (h.t < 0.25 || h.t > 8)
					continue;
				double lo = sc.Shade(h), hi = lo;
				bool edge = false;
				for (int k = 0; k < 4; k++) {
					const Hit q = sc.Cast(pose.t, pose.Rot(dir(k == 0 ? 1 : k == 1 ? -1 : 0, k == 2 ? 1 : k == 3 ? -1 : 0)));
					const double v = sc.Shade(q);
					lo = std::min(lo, v), hi = std::max(hi, v), edge |= fabs(1 / q.t - 1 / h.t) > 0.15;
				}
				const V3 d = dir(0, 0);
				const float df[3] = {(float)d.x, (float)d.y, (float)d.z};
				int r, c;
				float fr, fc;
				mesh.Locate(df, r, fr, c, fc);
				const float *q = &inv[(size_t)r * W + c];
				const double drawn = (q[0] * (1 - fc) + q[1] * fc) * (1 - fr) + (q[W] * (1 - fc) + q[W + 1] * fc) * fr;
				const std::pair<double, double> e(ParallaxDeg(1 / drawn, h.t), std::min(1.0, (hi - lo) * 230 / 20));
				all.v.push_back(e);
				if (edge)
					edges.v.push_back(e);
				if (h.obj == 11)
					hand.v.push_back(e);
			}
	}
	printf("live: noise %.1f contrast %.2f, a depth every %d frames, head turning %.0f deg/s: %.2f ms a depth\n", noise, contrast, every, turnDegPerS,
	       ms / updates);
	all.Print("the view"), edges.Print("at depth edges"), hand.Print("the hand");
	return 0;
}

static int RunReal(const char *ringFile, int slotIdx)
{
	Rigs R;
	if (!R.Init(true))
		return 1;
	FILE *f = fopen(ringFile, "rb");
	if (!f) {
		fprintf(stderr, "cannot open %s\n", ringFile);
		return 1;
	}
	std::vector<uint8_t> data;
	uint8_t buf[65536];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
		data.insert(data.end(), buf, buf + n);
	fclose(f);
	const q1cam_ring_header *hdr = (const q1cam_ring_header *)data.data();
	if (hdr->magic != Q1CAM_RING_MAGIC || slotIdx >= (int)hdr->slot_count)
		return 1;
	const q1cam_ring_slot &s = hdr->slot[slotIdx];
	const uint8_t *px = data.data() + hdr->header_size + (size_t)slotIdx * hdr->slot_bytes;
	std::vector<uint8_t> img[4];
	for (uint32_t c = 0; c < s.ncams && c < 4; c++)
		if (s.cam[c].present && s.cam[c].cam_id < 4)
			img[s.cam[c].cam_id].assign(px + s.cam[c].offset, px + s.cam[c].offset + 640 * 480);
	for (int i = 0; i < 4; i++)
		if (img[i].empty()) {
			fprintf(stderr, "camera %d missing in slot\n", i);
			return 1;
		}
	const char *out = getenv("DENSE_OUT");
	R.bottom.Compute(img[0].data(), img[2].data(), 640);
	R.top.Compute(img[1].data(), img[3].data(), 640);
	R.grid.Update();
	R.old.Compute(img[0].data(), img[2].data(), 640);
	printf("real frames, slot %d\n", slotIdx);
	DiscardPrintRig("bottom rig", R.bottom);
	DiscardPrintRig("top rig   ", R.top);
	int c = 0, cells = R.grid.Cols() * R.grid.Rows(), meas = 0;
	for (int i = 0; i < cells; i++)
		meas += R.grid.CellSource(i) == StereoDense::kMeasured, c += R.grid.Confidence(i) > 0;
	int oc = 0;
	for (int i = 0; i < R.old.Cols() * R.old.Rows(); i++)
		oc += R.old.Confidence(i) > 0;
	printf("  dense grid: %d of %d cells measured (%.0f%%); old sweep: %d of %d confident (%.0f%%)\n", meas, cells, 100.0 * meas / cells, oc,
	       R.old.Cols() * R.old.Rows(), 100.0 * oc / (R.old.Cols() * R.old.Rows()));
	// depth histogram of the dense grid's measured cells
	int hist[8] = {};
	static const double lim[7] = {0.4, 0.6, 0.9, 1.3, 2.0, 3.0, 5.0};
	for (int i = 0; i < cells; i++)
		if (R.grid.CellSource(i) == StereoDense::kMeasured) {
			int b = 0;
			while (b < 7 && R.grid.Depth(i) >= lim[b])
				b++;
			hist[b]++;
		}
	printf("  measured depth histogram (<0.4 .6 .9 1.3 2 3 5 >5 m): %d %d %d %d %d %d %d %d\n", hist[0], hist[1], hist[2], hist[3], hist[4], hist[5], hist[6], hist[7]);
	for (int i = 0; i < 4; i++)
		WritePGM(out, ("realcam" + std::to_string(i)).c_str(), img[i].data(), 640, 480);
	WriteDisp(out, "real_bottom", R.bottom);
	WriteDisp(out, "real_top", R.top);
	return 0;
}

// compute only: n x one rig on frames from a ring copy (for instruction counting under qemu: see the notes)
static int RunCount(const char *ringFile, int n, char which)
{
	Rigs R;
	if (!R.Init(true))
		return 1;
	FILE *f = fopen(ringFile, "rb");
	if (!f)
		return 1;
	std::vector<uint8_t> data;
	uint8_t buf[65536];
	size_t k;
	while ((k = fread(buf, 1, sizeof(buf), f)) > 0)
		data.insert(data.end(), buf, buf + k);
	fclose(f);
	const q1cam_ring_header *hdr = (const q1cam_ring_header *)data.data();
	const q1cam_ring_slot &s = hdr->slot[0];
	const uint8_t *px = data.data() + hdr->header_size;
	std::vector<uint8_t> img[4];
	for (uint32_t c = 0; c < s.ncams && c < 4; c++)
		img[s.cam[c].cam_id].assign(px + s.cam[c].offset, px + s.cam[c].offset + 640 * 480);
	fprintf(stderr, "START\n");
	for (int i = 0; i < n; i++) {
		if (which == 'b')
			R.bottom.Compute(img[0].data(), img[2].data(), 640);
		else if (which == 't')
			R.top.Compute(img[1].data(), img[3].data(), 640);
		else
			R.grid.Update();
	}
	fprintf(stderr, "DONE\n");
	return 0;
}

static int RunBench(int n)
{
	Rigs R;
	if (!R.Init(true))
		return 1;
	Scene sc;
	Rng rng;
	std::vector<uint8_t> img[4];
	Pose pose;
	for (int i = 0; i < 4; i++)
		RenderCam(sc, R.cams[i], pose, 2.0, 1.0, img[i], rng);
	double tb = 0, tt = 0, tg = 0, to = 0, st[3] = {0, 0, 0};
	for (int i = 0; i < n + 5; i++) {
		double a = NowMs();
		R.bottom.Compute(img[0].data(), img[2].data(), 640);
		double b = NowMs();
		R.top.Compute(img[1].data(), img[3].data(), 640);
		double c = NowMs();
		R.grid.Update();
		double d = NowMs();
		R.old.Compute(img[0].data(), img[2].data(), 640);
		double e = NowMs();
		if (i >= 5) {
			tb += b - a, tt += c - b, tg += d - c, to += e - d;
			const StereoDenseRig::Stats &s = R.bottom.LastStats();
			st[0] += s.msRectify, st[1] += s.msMatch, st[2] += s.msFilter;
		}
	}
	printf("bench over %d frames (this machine, not the headset): bottom rig %.2f ms (rectify %.2f match %.2f filter %.2f), top rig %.2f ms, "
	       "grid update %.2f ms, old plane sweep %.2f ms\n",
	       n, tb / n, st[0] / n, st[1] / n, st[2] / n, tt / n, tg / n, to / n);
	return 0;
}

int main(int argc, char **argv)
{
	std::string mode = argc > 1 ? argv[1] : "synth";
	if (mode == "synth")
		return RunSynth(argc > 2 ? atoi(argv[2]) : 0, argc > 3 ? atof(argv[3]) : 2.0, argc > 4 ? atof(argv[4]) : 1.0);
	if (mode == "still")
		return RunStill(argc > 2 ? atof(argv[2]) : 2.0, argc > 3 ? atof(argv[3]) : 1.0, argc > 4 ? atoi(argv[4]) : 40);
	if (mode == "seq")
		return RunSeq(argc > 2 ? atof(argv[2]) : 2.0, argc > 3 ? atof(argv[3]) : 1.0);
	if (mode == "live")
		return RunLive(argc > 2 ? atof(argv[2]) : 2.0, argc > 3 ? atof(argv[3]) : 1.0, argc > 4 ? atoi(argv[4]) : 2, argc > 5 && atoi(argv[5]),
		               argc > 6 ? atof(argv[6]) : 0);
	if (mode == "real" && argc > 2)
		return RunReal(argv[2], argc > 3 ? atoi(argv[3]) : 0);
	if (mode == "count" && argc > 3)
		return RunCount(argv[2], atoi(argv[3]), argc > 4 ? argv[4][0] : 'b');
	if (mode == "bench")
		return RunBench(argc > 2 ? atoi(argv[2]) : 200);
	fprintf(stderr, "usage: dense_eval synth [scene noise contrast] | seq | live [noise contrast every top-each-time turn] | real <ring> [slot] | bench [n]\n");
	return 1;
}
