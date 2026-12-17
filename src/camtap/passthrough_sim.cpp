// What an eye sees of the passthrough, from end to end, on a rendered room (synth_scene.h): the four cameras at 30 Hz, the
// driver's depth (stereo_dense.h) and mesh (roomview_mesh.h) with their rates and delays, q1-ptprovider's picture of each
// eye, and vrcompositor drawing that picture on the mesh from the eye. Compared, pixel by pixel, with the room as the eye
// would see it at the picture's capture. Numbers for each scene, and with SIM_OUT=<dir> the pictures side by side
// (the truth, what is drawn).
//
// With SIM_TRUE_VIEWS the cameras' views of the depth are the truth.
//
//   passthrough_sim [scene=all] [model=3]   scenes: wave (an arm waved low in front), high (at eye level), reach (towards
//                                           the face and back), head (a still arm, the head moves), room (no arm, the head moves)
//                                           desk (sitting at a white one, looking about), sleeve (the same, an arm over it),
//                                           stretch (the same, the arm stretched out, in a light sleeve)
//                                           models: 1 the provider until 2026-12-17 (camtap's CPU composite), 3 each eye's own
//                                           picture, by the provider's GPU code (roomview_gpu.h; Mesa's software Vulkan does):
//                                           gray levels only
// Calibration: QUEST1_CAMERA_CALIB (camera_calibration_v2.json). Build (WSL): see build_test.sh.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "../steamvr-quest1/camera_views.h"
#include "../steamvr-quest1/quest1_camera_ring.h"
#include "../steamvr-quest1/roomview_mesh.h"
#include "../steamvr-quest1/stereo_dense.h"
#include "roomview_gpu.h"
#include "synth_scene.h"

static const double kDeg = 180 / M_PI;
static double Len(V3 a) { return sqrt(Dot(a, a)); }
static V3 Unit(V3 a) { return a * (1 / Len(a)); }
static V3 InvRot(const Pose &p, V3 v) // world -> device
{
	return {p.R[0] * v.x + p.R[3] * v.y + p.R[6] * v.z, p.R[1] * v.x + p.R[4] * v.y + p.R[7] * v.z, p.R[2] * v.x + p.R[5] * v.y + p.R[8] * v.z};
}
static double EnvNum(const char *n, double d) { return getenv(n) ? atof(getenv(n)) : d; }

// ---- the cameras ---------------------------------------------------------------------------------------------------

struct Cameras
{
	std::vector<CamModel> c;
	std::vector<V3> dir[4];       // per pixel, the device-frame direction (0 0 0: outside the lens)
	std::vector<float> shade[4];  // vignetting
	bool lens = true;
	bool Init()
	{
		c.resize(4);
		for (int i = 0; i < 4; i++)
			c[i].id = i;
		LoadCalibration(c);
		for (int i = 0; i < 4; i++) {
			if (!c[i].calibrated)
				return false;
			dir[i].resize(640 * 480), shade[i].resize(640 * 480);
#pragma omp parallel for
			for (int y = 0; y < 480; y++)
				for (int x = 0; x < 640; x++) {
					const V3 r = ::Unproject(c[i], x, y);
					double px, py;
					const double back[3] = {r.x, r.y, r.z}, th = acos(std::max(-1.0, std::min(1.0, r.z)));
					// beyond the angle the model is meant for, its inverse does not come back to the pixel
					const bool ok = th < 1.5 && c[i].Project(back, px, py) && fabs(px - x) + fabs(py - y) < 0.1;
					dir[i][y * 640 + x] = ok ? DevDir(c[i], r) : V3{};
					shade[i][y * 640 + x] = lens ? (float)(1 - 0.45 * pow(th / 1.35, 2)) : 1;
				}
		}
		return true;
	}
	//! raw position (0..640, pixel centres at +0.5) -> device-frame direction
	bool Ray(int i, double px, double py, double d[3]) const
	{
		double r[3];
		if (!FisheyeRay([&](const double q[3], double &x, double &y) { return q[2] > 0.05 && c[i].Project(q, x, y); }, c[i].f, c[i].cx, c[i].cy, px - 0.5, py - 0.5, r))
			return false;
		const V3 v = DevDir(c[i], {r[0], r[1], r[2]});
		return d[0] = v.x, d[1] = v.y, d[2] = v.z, true;
	}
	V3 Pos(int i) const { return {c[i].t[0], c[i].t[1], c[i].t[2]}; }
	//! device-frame point -> raw pixel and the weight that rises over 40 px from the image's edge (0 = not seen)
	double See(int i, V3 p, double &px, double &py) const
	{
		const V3 q = p - Pos(i);
		double d[3];
		for (int k = 0; k < 3; k++)
			d[k] = c[i].R[0][k] * q.x + c[i].R[1][k] * q.y + c[i].R[2][k] * q.z;
		if (d[2] <= 0 || !c[i].Project(d, px, py))
			return 0;
		const double e = std::min({px, py, 639 - px, 479 - py});
		return e <= 0 ? 0 : std::min(1.0, e / 40);
	}
	void Render(const Scene &sc, const Pose &pose, double noise, uint32_t seed, std::vector<uint8_t> out[4]) const
	{
		for (int i = 0; i < 4; i++) {
			std::vector<float> lin(640 * 480);
			out[i].resize(640 * 480);
			const V3 o = pose.Apply(Pos(i));
#pragma omp parallel for schedule(dynamic, 8)
			for (int k = 0; k < 640 * 480; k++) {
				const V3 d = dir[i][k];
				lin[k] = d.x == 0 && d.y == 0 && d.z == 0 ? 0.02f : (float)sc.Shade(sc.Cast(o, pose.Rot(d))) * shade[i][k] * 230;
			}
#pragma omp parallel for
			for (int y = 0; y < 480; y++) {
				Rng rng;
				rng.s ^= (seed * 4 + i) * 7919ull + (uint64_t)y * 104729;
				rng.U(), rng.U();
				for (int x = 0; x < 640; x++) {
					float s = 0, w = 0;
					for (int dy = -1; dy <= 1; dy++)
						for (int dx = -1; dx <= 1; dx++) {
							const int xx = x + dx, yy = y + dy;
							if (xx < 0 || yy < 0 || xx >= 640 || yy >= 480)
								continue;
							const float k = (float)((dx ? 1 : 2) * (dy ? 1 : 2));
							s += k * lin[yy * 640 + xx], w += k;
						}
					out[i][y * 640 + x] = (uint8_t)std::max(0.0, std::min(255.0, s / w + noise * rng.G() + 0.5));
				}
			}
		}
	}
};

// ---- the driver's depth and mesh (camera.cpp) ------------------------------------------------------------------------

struct Grid //!< the driver's depth grid
{
	bool ok = false;
	std::vector<float> depth;
	Pose pose;
	StereoDense::Params p;
	double At(V3 d) const
	{
		if (!ok || d.z >= 0)
			return 3;
		const double az = atan2(d.x, -d.z) * kDeg, el = atan2(d.y, sqrt(d.x * d.x + d.z * d.z)) * kDeg;
		const double edge = std::min({az - p.azMinDeg, p.azMaxDeg - az, el - p.elMinDeg, p.elMaxDeg - el});
		if (edge <= 0)
			return 3;
		const double gx = (az - p.azMinDeg) / (p.azMaxDeg - p.azMinDeg) * p.cols - 0.5, gy = (p.elMaxDeg - el) / (p.elMaxDeg - p.elMinDeg) * p.rows - 0.5;
		return 3 + (q1cam_depth_at(depth.data(), p.cols, p.rows, (float)gx, (float)gy) - 3) * std::min(1.0, edge / 10);
	}
	//! the distance along a ray (device frame of `head`) to the grid's surface
	double March(const Pose &head, V3 o, V3 d) const
	{
		const V3 O = InvRot(pose, head.Apply(o) - pose.t), D = InvRot(pose, head.Rot(d));
		double s = 3;
		for (int it = 0; it < 12; it++) {
			const V3 x = O + D * s;
			const double r = Len(x), step = At(x * (1 / r)) - r;
			s = std::max(0.15, std::min(30.0, s + step));
			if (fabs(step) < 0.002)
				break;
		}
		return s;
	}
};

struct Driver
{
	StereoDenseRig bottom, top;
	StereoDense dense;
	CameraViews views;
	StereoDense::Params p;
	RoomviewMeshLayout layout;
	std::vector<V3> dirs;
	std::vector<double> tgt, cur;
	Pose meshPose, last;
	Grid grid;
	double lastT = -1, easeT = 0;
	int turn = 0;
	std::vector<uint8_t> known; //!< the grid's cells that are measured
	bool Init(const Cameras &cams)
	{
		auto rig = [&](StereoDenseRig &r, int l, int q, int w) {
			const CamModel &a = cams.c[l], &b = cams.c[q];
			StereoDenseRig::Params rp;
			rp.rectW = w;
			double v[3];
			for (int i = 0; i < 3; i++)
				v[i] = a.R[i][2] + b.R[i][2];
			if (l == 0) // as camera.cpp aims it
				BottomPairView(v);
			auto proj = [](CamModel c) {
				return [c](const double p[3], double &px, double &py) {
					const double q[3] = {p[0] - c.t[0], p[1] - c.t[1], p[2] - c.t[2]};
					double d[3];
					for (int i = 0; i < 3; i++)
						d[i] = c.R[0][i] * q[0] + c.R[1][i] * q[1] + c.R[2][i] * q[2];
					return d[2] > 0 && c.Project(d, px, py);
				};
			};
			return r.Configure(rp, proj(a), proj(b), a.t, b.t, v, a.w, a.h);
		};
		if (!rig(bottom, 0, 2, 160) || !rig(top, 1, 3, 96))
			return false;
		dense.Configure(p);
		dense.AddRig(&bottom), dense.AddRig(&top);
		for (float th : layout.theta)
			for (float ph : layout.phi)
				dirs.push_back({sin(th) * cos(ph), cos(th), sin(th) * sin(ph)});
		grid.p = p;
		CameraViews::Camera vc[4];
		for (int i = 0; i < 4; i++) {
			const CamModel *m = &cams.c[i];
			memcpy(vc[i].pos, m->t, sizeof(vc[i].pos));
			vc[i].ray = [&cams, i](double x, double y, double d[3]) { return cams.Ray(i, x, y, d); };
			vc[i].project = [&cams, i](const double q[3], double &x, double &y) { return cams.See(i, {q[0], q[1], q[2]}, x, y) > 0; };
		}
		views.Configure(vc, bottom, 0, 2, 1, 3, p);
		return true;
	}
	void Depth(const std::vector<uint8_t> img[4], const Pose &head, double T, bool both)
	{
		// as camera.cpp's DenseStep: the cameras' views of every frame set, with the grid of one before; then every third time the
		// grid, with the top pair every sixth
		const uint8_t *im[4] = {img[0].data(), img[1].data(), img[2].data(), img[3].data()};
		bottom.Compute(im[0], im[2], 640);
		if (!grid.ok)
			grid.ok = true, grid.pose = head, grid.depth.assign(p.cols * p.rows, (float)p.defaultDepthM);
		const double cosStep = (head.R[0] * last.R[0] + head.R[1] * last.R[1] + head.R[2] * last.R[2] + head.R[3] * last.R[3] + head.R[4] * last.R[4] +
		                        head.R[5] * last.R[5] + head.R[6] * last.R[6] + head.R[7] * last.R[7] + head.R[8] * last.R[8] - 1) / 2;
		float from[12]; // this head's frame -> the grid's
		for (int c = 0; c < 4; c++) {
			const V3 v = InvRot(grid.pose, c < 3 ? head.Rot({c == 0 ? 1. : 0., c == 1 ? 1. : 0., c == 2 ? 1. : 0.}) : head.t - grid.pose.t);
			from[c] = (float)v.x, from[4 + c] = (float)v.y, from[8 + c] = (float)v.z;
		}
		views.Update(bottom, im, grid.depth.data(), known.empty() ? nullptr : known.data(), from, true, cosStep < cos(0.5 / kDeg) || Len(head.t - last.t) > 0.02);
		last = head;
		if (turn++ % 3 == 0 || both) {
			const bool doTop = turn % 6 == 1 || both;
			if (doTop)
				top.Compute(im[1], im[3], 640);
			dense.SetRigFresh(1, doTop);
			double m[12];
			head.M34(m);
			dense.SetPose(m);
			std::vector<float> g(p.cols * p.rows);
			views.CellGrays(im, grid.depth.data(), g.data());
			dense.SetGrays(g.data());
			dense.Update(lastT >= 0 ? T - lastT : 0.1);
			lastT = T;
			grid.pose = head, known.resize(g.size());
			for (int i = 0; i < p.cols * p.rows; i++)
				grid.depth[i] = dense.Depth(i), known[i] = dense.CellSource(i) == StereoDense::kMeasured || dense.CellSource(i) == StereoDense::kFused;
		}
		tgt.resize(dirs.size());
		for (size_t i = 0; i < dirs.size(); i++)
			tgt[i] = grid.At(dirs[i]);
	}
	void Ease(double now, bool ease)
	{
		const double a = cur.size() == tgt.size() && ease ? 1 - exp(-(now - easeT) / 0.03) : 1;
		easeT = now;
		cur.resize(tgt.size());
		for (size_t i = 0; i < tgt.size(); i++)
			cur[i] += a * (tgt[i] - cur[i]);
	}
};

// ---- the provider's picture --------------------------------------------------------------------------------------------

struct Source
{
	int cam;
	double px, py, w;
};

//! one eye's picture: where it was taken from, and where each of its directions comes from in the cameras
struct Picture
{
	Pose head;   // at the capture
	double T = 0;
	V3 centre;   // of the virtual camera, device frame
	std::function<void(V3, std::vector<Source> &)> look;
	std::function<double(V3)> gray; // or only its gray level (model 3)
};

static void Blend(const Cameras &cams, int b, int t, V3 P, double scale, std::vector<Source> &out, double *weight = nullptr)
{
	double px[2], py[2];
	const double w0 = cams.See(b, P, px[0], py[0]), w1 = cams.See(t, P, px[1], py[1]);
	const double a = w1 * (1 - w0), den = a + w0;
	if (weight)
		*weight = std::max(w0, w1);
	if (den <= 0)
		return;
	if (w0 > 0)
		out.push_back({b, px[0], py[0], scale * w0 / den});
	if (a > 0)
		out.push_back({t, px[1], py[1], scale * a / den});
}

//! 2026-12-17's provider: the virtual camera at the bottom camera, its own two cameras through a 3 m sphere, the nose side
//! from the other two through the depth
static Picture PictureV1(const Cameras &cams, int eye, const Grid &grid, const Pose &head, double T)
{
	Picture p;
	p.head = head, p.T = T;
	const int b = eye ? 2 : 0, t = b + 1, ob = eye ? 0 : 2, ot = ob + 1;
	p.centre = cams.Pos(b);
	const V3 o = p.centre;
	p.look = [=, &cams](V3 d, std::vector<Source> &out) {
		const double bb = Dot(o, d), cc = Dot(o, o) - 9, s = -bb + sqrt(std::max(0.0, bb * bb - cc));
		std::vector<Source> own, other;
		double w;
		Blend(cams, b, t, o + d * s, 1, own, &w);
		const double az = atan2(d.x, -d.z) * kDeg * (eye ? -1 : 1);
		double share = 1;
		if (w < 0.5 && az > 25 && az < 64) {
			Blend(cams, ob, ot, o + d * grid.March(head, o, d), 1, other);
			if (!other.empty())
				share = own.empty() ? 0 : 2 * w;
		}
		for (Source q : own)
			q.w *= share, out.push_back(q);
		for (Source q : other)
			q.w *= 1 - share, out.push_back(q);
	};
	return p;
}

struct World
{
	Scene sc;
	Pose head;
};

static const double kEyePictureF = 191;
static void EyeOrder(int eye, int order[4]) // its bottom and top camera, the other side's
{
	const int o[2][4] = {{0, 1, 2, 3}, {2, 3, 0, 1}};
	memcpy(order, o[eye], sizeof(o[eye]));
}

//! Each eye's own picture, by the provider's own GPU code: its gray levels.
struct Gpu
{
	RoomviewGpu g;
	int target[2] = {-1, -1};
	Pose last; // the head at the last pictures
	bool drawn = false;
	bool Init(const Cameras &cams)
	{
		float pos[4][3], centre[4][2];
		for (int k = 0; k < 4; k++)
			centre[k][0] = (float)cams.c[k].cx, centre[k][1] = (float)cams.c[k].cy;
		for (int k = 0; k < 4; k++)
			for (int i = 0; i < 3; i++)
				pos[k][i] = (float)cams.c[k].t[i];
		if (!g.Init([&](int k, double px, double py, double d[3]) { return cams.Ray(k, px, py, d); }, pos, centre, (float)kEyePictureF) ||
		    (target[0] = g.AddTarget(-1, 0)) < 0 || (target[1] = g.AddTarget(-1, 0)) < 0) {
			fprintf(stderr, "no GPU picture: %s\n", g.Why());
			return false;
		}
		printf("drawn by %s\n", g.DeviceName());
		return true;
	}
	void Draw(const std::vector<uint8_t> img[4], const CameraViews &views, double ipd, const Pose &head, double T, Picture out[2])
	{
		const uint8_t *im[4] = {img[0].data(), img[1].data(), img[2].data(), img[3].data()};
		const uint16_t *inv[4] = {views.Vertices(0), views.Vertices(1), views.Vertices(2), views.Vertices(3)};
		RoomviewGpu::Eye eye[2];
		for (int e = 0; e < 2; e++)
			eye[e].pos[0] = (float)(e ? ipd / 2 : -ipd / 2), EyeOrder(e, eye[e].order);
		float turn[9]; // the head's turn since the last pictures: last^T now
		for (int i = 0; i < 3; i++)
			for (int j = 0; j < 3; j++)
				turn[i * 3 + j] = (float)(last.R[i] * head.R[j] + last.R[3 + i] * head.R[3 + j] + last.R[6 + i] * head.R[6 + j]);
		const bool turned = drawn;
		last = head, drawn = true;
		if (!g.Draw(im, inv, eye, target, turned ? turn : nullptr))
			return;
		for (int e = 0; e < 2; e++) {
			auto px = std::make_shared<std::vector<float>>(640 * 480);
			for (int y = 0; y < 480; y++)
				for (int x = 0; x < 640; x++) {
					const double v = g.Pixels(target[e])[y * g.Pitch(target[e]) + x * 4 + 1] / 255.0;
					(*px)[y * 640 + x] = (float)(v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4));
				}
			out[e].head = head, out[e].T = T, out[e].centre = {eye[e].pos[0], 0, 0};
			out[e].gray = [px](V3 d) {
				const double side = sqrt(d.x * d.x + d.y * d.y), s = side > 1e-9 ? atan2(side, -d.z) / side * kEyePictureF : 0;
				const double x = std::max(0.0, std::min(638.99, 319.5 + d.x * s)), y = std::max(0.0, std::min(478.99, 239.5 - d.y * s));
				const int ix = (int)x, iy = (int)y;
				const float *q = &(*px)[iy * 640 + ix];
				return (q[0] * (1 - (x - ix)) + q[1] * (x - ix)) * (1 - (y - iy)) + (q[640] * (1 - (x - ix)) + q[641] * (x - ix)) * (y - iy);
			};
		}
	}
};

// ---- the display -------------------------------------------------------------------------------------------------------

static const int kEyeW = 420, kEyeH = 420;
static const double kEyeF = 210; // 90 x 90 degrees, 3.7 pixels a degree

//! vrcompositor's roomview: the mesh seen from the eye; per pixel the point on it (device frame of `at`)
static void DrawMesh(const Driver &d, const std::vector<double> &radius, const Pose &meshPose, const Pose &at, V3 eye, std::vector<V3> &pos)
{
	std::vector<float> z(kEyeW * kEyeH, 1e9f);
	pos.assign(kEyeW * kEyeH, V3{});
	std::vector<V3> v(d.dirs.size());
	for (size_t i = 0; i < v.size(); i++)
		v[i] = InvRot(at, meshPose.Apply(d.dirs[i] * radius[i]) - at.t);
	const int segs = d.layout.Segments();
	for (int r = 0; r < d.layout.Rings(); r++)
		for (int s = 0; s < segs; s++) {
			const int a = r * (segs + 1) + s, b = a + segs + 1, tri[2][3] = {{a, a + 1, b}, {a + 1, b + 1, b}};
			for (auto &t : tri) {
				double x[3], y[3], iz[3];
				bool ok = true;
				for (int k = 0; k < 3; k++) {
					const V3 q = v[t[k]] - eye;
					if (q.z > -0.02) {
						ok = false;
						break;
					}
					iz[k] = -1 / q.z, x[k] = q.x * iz[k] * kEyeF + kEyeW / 2, y[k] = -q.y * iz[k] * kEyeF + kEyeH / 2;
				}
				if (!ok)
					continue;
				const double area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
				if (fabs(area) < 1e-9)
					continue;
				const int x0 = std::max(0, (int)floor(std::min({x[0], x[1], x[2]}))), x1 = std::min(kEyeW - 1, (int)ceil(std::max({x[0], x[1], x[2]})));
				const int y0 = std::max(0, (int)floor(std::min({y[0], y[1], y[2]}))), y1 = std::min(kEyeH - 1, (int)ceil(std::max({y[0], y[1], y[2]})));
				for (int j = y0; j <= y1; j++)
					for (int i = x0; i <= x1; i++) {
						const double X = i + 0.5, Y = j + 0.5;
						const double l1 = ((X - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (Y - y[0])) / area;
						const double l2 = ((x[1] - x[0]) * (Y - y[0]) - (X - x[0]) * (y[1] - y[0])) / area, l0 = 1 - l1 - l2;
						if (l0 < -1e-9 || l1 < -1e-9 || l2 < -1e-9)
							continue;
						const double w = l0 * iz[0] + l1 * iz[1] + l2 * iz[2];
						if (1 / w >= z[j * kEyeW + i])
							continue;
						z[j * kEyeW + i] = (float)(1 / w);
						pos[j * kEyeW + i] = (v[t[0]] * (l0 * iz[0]) + v[t[1]] * (l1 * iz[1]) + v[t[2]] * (l2 * iz[2])) * (1 / w);
					}
			}
		}
}

struct Tally
{
	std::vector<float> off;
	double wrong = 0, gray = 0;
	long n = 0;
	void Print(const char *name)
	{
		if (!n)
			return;
		if (off.empty()) {
			printf("    %-22s gray levels off %.1f\n", name, gray / n);
			return;
		}
		std::sort(off.begin(), off.end());
		double s = 0;
		long one = 0;
		for (float v : off)
			s += v, one += v > 1;
		printf("    %-22s off by %.2f deg (p90 %.2f), over 1 deg %4.1f %%, the wrong surface %4.1f %%, gray levels off %.1f\n", name, s / off.size(),
		       off[off.size() * 9 / 10], 100.0 * one / off.size(), 100 * wrong / n, gray / n);
	}
};

static void SavePgm(const std::string &path, const std::vector<uint8_t> &g, int w, int h)
{
	if (FILE *f = fopen(path.c_str(), "wb")) {
		fprintf(f, "P5\n%d %d\n255\n", w, h);
		fwrite(g.data(), 1, g.size(), f), fclose(f);
	}
}

// ---- a scene played ------------------------------------------------------------------------------------------------------

static Pose Yawed(double yaw, double pitch, V3 t) // degrees, the pitch up
{
	Pose p = YawPose(yaw, t);
	const double a = pitch / kDeg, c = cos(a), s = sin(a), R[9] = {p.R[0], p.R[1], p.R[2], p.R[3], p.R[4], p.R[5], p.R[6], p.R[7], p.R[8]};
	for (int r = 0; r < 3; r++)
		p.R[r * 3 + 1] = R[r * 3 + 1] * c + R[r * 3 + 2] * s, p.R[r * 3 + 2] = -R[r * 3 + 1] * s + R[r * 3 + 2] * c;
	return p;
}

static World At(const std::string &scene, double t)
{
	World w;
	w.sc.contrast = EnvNum("SIM_CONTRAST", 0.4);
	const double s = sin(2 * M_PI * 0.5 * t), c = cos(2 * M_PI * 0.5 * t); // 0.5 Hz
	if (scene != "room")
		w.sc.OpenHand();
	w.sc.handPos = {0.05, -0.12, -0.42};
	if (scene == "wave")
		w.sc.handPos = {0.05 + 0.28 * s, -0.17 + 0.03 * c, -0.42}; // 0.9 m/s at its fastest
	else if (scene == "high")
		w.sc.handPos = {0.05 + 0.28 * s, -0.02 + 0.05 * c, -0.42};
	else if (scene == "reach")
		w.sc.handPos = {0.06, -0.10, -0.42 + 0.13 * s};
	if (scene == "table")
		w.sc.desk = true, w.sc.handPos = {0.05 + 0.05 * s, 0.02, -0.42};
	if (scene == "desk" || scene == "sleeve") { // sitting at a desk, looking about; an arm in a dark sleeve over it
		w.sc.office = true;
		if (scene == "desk")
			w.sc.arm.clear();
		w.sc.handPos = {0.10 + 0.12 * s, -0.17 + 0.03 * c, -0.42};
		w.head = Yawed(2 + 6 * s, -32 + 3 * c, {0.03 * s, 0.01 * c, 0.02 * c});
	}
	if (scene == "stretch") { // an arm in a light sleeve stretched out over the desk
		w.sc.office = w.sc.light = true, w.sc.StretchedArm();
		w.sc.handPos = {0.04 + 0.06 * s, -0.10 + 0.03 * c, -0.50};
		w.head = Yawed(2 + 4 * s, -14 + 3 * c, {0.03 * s, 0.01 * c, 0.02 * c});
	}
	if (scene == "head" || scene == "room")
		w.head = YawPose(12 * s, {0.10 * s, 0.02 * c, 0.04 * c});
	return w;
}

static void Play(const Cameras &cams, const std::string &scene, int model, Gpu *gpu)
{
	const double noise = EnvNum("SIM_NOISE", 5), arrive = 0.030, depthMs = EnvNum("SIM_DEPTH_MS", 18) / 1000, pictureMs = 0.010;
	const double depthHz = EnvNum("SIM_DEPTH_HZ", model == 1 ? 15 : 30), ipd = 0.063, seconds = EnvNum("SIM_SECONDS", 2.2);
	const bool perfect = EnvNum("SIM_PERFECT", 0) != 0; // the depth grid from the truth
	const int every = (int)lround(30 / depthHz);
	const char *outDir = getenv("SIM_OUT");
	const bool showCam = getenv("SIM_CAMS") != nullptr; // the left picture: which camera (left eye: bottom, top, other bottom, other top)
	Driver drv;
	if (!drv.Init(cams))
		return;
	struct Event
	{
		double t;
		std::function<void()> run;
	};
	std::vector<Event> ev;
	struct Mesh
	{
		std::vector<double> r;
		Pose pose;
	} mesh;
	Picture pic[2];
	std::vector<uint8_t> img[4];
	Tally hand, around, rest;
	int shots = 0;
	double depthOff[4] = {}, depthBad[4] = {}, depthN[4] = {}; // bottom, top cameras; on the arm alone
	const int frames = (int)(seconds * 30);
	double nextShow = 0.45;
	// the depth for frame k is computed at its arrival (its result kept back until it is due)
	std::vector<std::pair<double, std::function<void()>>> later;
	auto runUntil = [&](double t) {
		std::sort(later.begin(), later.end(), [](auto &a, auto &b) { return a.first < b.first; });
		while (!later.empty() && later.front().first <= t) {
			auto f = later.front().second;
			later.erase(later.begin());
			f();
		}
	};
	auto show = [&](double now) {
		const World w = At(scene, now);
		for (int eye = 0; eye < 2; eye++) {
			if ((!pic[eye].look && !pic[eye].gray) || mesh.r.empty())
				return;
			const Picture &p = pic[eye];
			// the truth: the room as it was at the capture, from where the eye is now
			World was = At(scene, p.T);
			const V3 e = {eye ? ipd / 2 : -ipd / 2, 0, 0}, eW = w.head.Apply(e);
			std::vector<V3> pos;
			DrawMesh(drv, mesh.r, mesh.pose, w.head, e, pos);
			std::vector<uint8_t> truth(kEyeW * kEyeH), drawn(kEyeW * kEyeH), isHand(kEyeW * kEyeH), wrong(kEyeW * kEyeH);
			std::vector<float> off(kEyeW * kEyeH);
#pragma omp parallel for schedule(dynamic, 4)
			for (int j = 0; j < kEyeH; j++)
				for (int i = 0; i < kEyeW; i++) {
					const int k = j * kEyeW + i;
					const V3 d = w.head.Rot(Unit({(i + 0.5 - kEyeW / 2) / kEyeF, -(j + 0.5 - kEyeH / 2) / kEyeF, -1}));
					const Hit h = was.sc.Cast(eW, d);
					isHand[k] = h.obj == 11;
					const double tv = was.sc.Shade(h);
					truth[k] = (uint8_t)std::min(255.0, tv * 255);
					const V3 P = InvRot(p.head, w.head.Apply(pos[k]) - p.head.t); // the mesh's point in the capture's head frame
					if (p.gray) {
						drawn[k] = (uint8_t)std::min(255.0, p.gray(Unit(P - p.centre)) * 255 * 255 / 230);
						continue;
					}
					std::vector<Source> src;
					p.look(Unit(P - p.centre), src);
					double v = 0, best = 0;
					off[k] = 20, wrong[k] = 1;
					for (const Source &q : src) {
						const V3 r = ::Unproject(cams.c[q.cam], q.px, q.py);
						const V3 o = p.head.Apply(cams.Pos(q.cam));
						const Hit g = was.sc.Cast(o, p.head.Rot(DevDir(cams.c[q.cam], r)));
						v += q.w * was.sc.Shade(g);
						if (q.w > best) {
							best = q.w;
							off[k] = (float)(acos(std::min(1.0, Dot(Unit(g.p - eW), d))) * kDeg);
							wrong[k] = (g.obj == 11) != (h.obj == 11);
						}
					}
					drawn[k] = (uint8_t)std::min(255.0, v * 255);
					if (showCam) {
						best = 0;
						for (const Source &q : src)
							if (q.w > best)
								best = q.w, truth[k] = (uint8_t)(40 + 60 * (eye ? (q.cam + 2) % 4 : q.cam));
					}
				}
			// "around": within 6 degrees of the hand
			const int R = 22;
			std::vector<uint8_t> near(kEyeW * kEyeH, 0);
			for (int j = 0; j < kEyeH; j += 2)
				for (int i = 0; i < kEyeW; i += 2)
					if (isHand[j * kEyeW + i])
						for (int y = std::max(0, j - R); y <= std::min(kEyeH - 1, j + R); y += 2)
							for (int x = std::max(0, i - R); x <= std::min(kEyeW - 1, i + R); x += 2)
								if ((x - i) * (x - i) + (y - j) * (y - j) <= R * R)
									near[y * kEyeW + x] = 1;
			for (int j = 0; j < kEyeH; j += 2)
				for (int i = 0; i < kEyeW; i += 2) {
					const int k = j * kEyeW + i;
					Tally &t = isHand[k] ? hand : near[k] ? around : rest;
					if (!p.gray)
						t.off.push_back(off[k]), t.wrong += wrong[k];
					t.gray += abs((int)truth[k] - (int)drawn[k]), t.n++;
				}
			if (outDir && eye == 0) {
				std::vector<uint8_t> both(2 * kEyeW * kEyeH);
				for (int j = 0; j < kEyeH; j++)
					memcpy(&both[j * 2 * kEyeW], &truth[j * kEyeW], kEyeW), memcpy(&both[j * 2 * kEyeW + kEyeW], &drawn[j * kEyeW], kEyeW);
				char name[256];
				snprintf(name, sizeof(name), "%s/%s-m%d-%02d.pgm", outDir, scene.c_str(), model, shots);
				SavePgm(name, both, 2 * kEyeW, kEyeH);
			}
		}
		shots++;
	};
	for (int k = 0; k < frames; k++) {
		const double T = k / 30.0, arr = T + arrive;
		while (nextShow < arr) {
			runUntil(nextShow);
			show(nextShow);
			nextShow += 11 / 72.0 + 0.0031; // sliding over the camera's phase
		}
		runUntil(arr);
		const World w = At(scene, T);
		cams.Render(w.sc, w.head, noise, (uint32_t)k, img);
		auto publish = [&] { mesh.r = drv.cur, mesh.pose = drv.grid.pose; };
		const Grid before = drv.grid; // what the provider finds when the frame set comes
		if (k % every == 0) {
			drv.Depth(img, w.head, T, perfect);
			if (perfect) {
				for (int i = 0; i < drv.p.cols * drv.p.rows; i++) {
					const double *d = drv.dense.Direction(i);
					drv.grid.depth[i] = (float)w.sc.Cast(w.head.t, w.head.Rot({d[0], d[1], d[2]})).t;
				}
				for (size_t i = 0; i < drv.dirs.size(); i++)
					drv.tgt[i] = drv.grid.At(drv.dirs[i]);
			}
			const std::vector<double> tgt = drv.tgt;
			const Grid g = drv.grid;
			later.push_back({arr + depthMs, [&, tgt, g, arr, depthMs] {
				                 drv.Ease(arr + depthMs, true);
				                 mesh.r = drv.cur, mesh.pose = g.pose;
			                 }});
		} else if (!drv.tgt.empty()) {
			drv.Ease(arr, true);
			publish();
		}
		if (getenv("SIM_TRUE_VIEWS")) // what is left is the drawing's
			for (int c = 0; c < 4; c++)
				for (int i = 0; i < CameraViews::kVerts; i++) {
					double d[3];
					if (cams.Ray(c, i % CameraViews::kCols * 8, i / CameraViews::kCols * 8, d))
						const_cast<uint16_t *>(drv.views.Vertices(c))[i] = (uint16_t)(Q1CAM_VIEW_SCALE / std::max(0.14, w.sc.Cast(w.head.Apply(cams.Pos(c)), w.head.Rot({d[0], d[1], d[2]})).t));
				}
		for (int c = 0; c < 4 && k > 9; c++) // each camera's depth against the truth, in the degrees that 8 cm make of the difference
			for (int i = 0; i < CameraViews::kVerts; i++) {
				const int x = i % CameraViews::kCols * 8, y = i / CameraViews::kCols * 8;
				double d[3];
				if (hypot(x - 320, y - 240) > 300 || !cams.Ray(c, x, y, d))
					continue;
				const V3 D = {d[0], d[1], d[2]};
				if (D.z > -cos(60 / kDeg)) // what an eye looks at
					continue;
				const Hit h = w.sc.Cast(w.head.Apply(cams.Pos(c)), w.head.Rot(D));
				const double off = fabs(1 / h.t - drv.views.Vertices(c)[i] / Q1CAM_VIEW_SCALE) * 0.08 * kDeg;
				depthOff[c % 2] += off, depthBad[c % 2] += off > 1, depthN[c % 2]++;
				if (h.obj == 11)
					depthOff[2 + c % 2] += off, depthBad[2 + c % 2] += off > 1, depthN[2 + c % 2]++;
			}
		if (outDir && k % 5 == 4) { // each camera's depth: the truth above, what the driver has below (white = 25 cm)
			const int C = CameraViews::kCols, R = CameraViews::kRows;
			std::vector<uint8_t> maps(8 * C * R);
			for (int c = 0; c < 4; c++)
				for (int i = 0; i < C * R; i++) {
					double d[3], inv = 0;
					if (cams.Ray(c, i % C * 8, i / C * 8, d))
						inv = 1 / w.sc.Cast(w.head.Apply(cams.Pos(c)), w.head.Rot({d[0], d[1], d[2]})).t;
					const size_t at = (size_t)(i / C) * 4 * C + c * C + i % C;
					maps[at] = (uint8_t)std::min(255.0, inv * 64);
					maps[at + 4 * C * R] = (uint8_t)std::min(255.0f, drv.views.Vertices(c)[i] / Q1CAM_VIEW_SCALE * 64);
				}
			char name[256];
			snprintf(name, sizeof(name), "%s/%s-depth-%02d.pgm", outDir, scene.c_str(), k);
			SavePgm(name, maps, 4 * C, 2 * R);
		}
		// the provider waits for this frame set's own depth (model 3), or takes the one it finds (1)
		const double due = arr + (model == 1 ? pictureMs : depthMs + 0.004);
		if (!drv.grid.ok)
			continue;
		Picture p[2];
		if (model == 3 && !getenv("SIM_DEPTH_ONLY"))
			gpu->Draw(img, drv.views, ipd, w.head, T, p);
		for (int eye = 0; eye < 2; eye++) {
			if (model == 1)
				p[eye] = PictureV1(cams, eye, before, w.head, T);
			const Picture q = p[eye];
			later.push_back({due, [&, q, eye] { pic[eye] = q; }});
		}
	}
	printf("%s, model %d, contrast %.2f%s:\n", scene.c_str(), model, At(scene, 0).sc.contrast, perfect ? ", perfect depth" : "");
	for (int t = 0; t < 4; t++)
		if (depthN[t])
			printf("    the %s cameras' depth%s off by %.2f deg at 8 cm, over 1 deg %4.1f %%\n", t % 2 ? "top" : "bottom", t / 2 ? ", on the arm" : "", depthOff[t] / depthN[t],
			       100 * depthBad[t] / depthN[t]);
	hand.Print("the hand"), around.Print("within 6 deg of it"), rest.Print("the rest");
	fflush(stdout);
}

int main(int argc, char **argv)
{
	Cameras cams;
	cams.lens = argc <= 2 || atoi(argv[2]) != 3; // the GPU's picture is compared by its gray levels: no vignetting then
	if (!cams.Init()) {
		fprintf(stderr, "no calibration (QUEST1_CAMERA_CALIB)\n");
		return 1;
	}
	const std::string which = argc > 1 ? argv[1] : "all";
	const int model = argc > 2 ? atoi(argv[2]) : 3;
	Gpu gpu;
	if (model == 3 && !gpu.Init(cams))
		return 1;
	for (const char *s : {"wave", "high", "reach", "head", "room", "table", "desk", "sleeve", "stretch"})
		if (which == "all" || which.find(s) != std::string::npos)
			Play(cams, s, model, &gpu);
	return 0;
}
