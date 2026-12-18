// wmr_optical.h: the WMR controllers' pose from their LEDs in the Quest's CONTROLLER frames (docs/wmr-controllers.md,
// "Optical tracking"). Pure math, no SteamVR: the blobs of a frame, the cameras' Fisheye62 model, the LEDs' positions
// and normals from the controller's configuration, the IMU's orientation as a guide. test_wmr_optical.cpp checks it on
// synthetic frames.
//
// Frames: "world" is SteamVR's raw tracking space (y up); a camera's rays are put there with the head pose at the frame's
// capture. A controller's pose is its body frame (OpenXR axes, origin at its IMU: the configuration's IMU translation is
// zero) in the world. The IMU knows the controller's tilt (gravity) but not its heading: world = Ry(yaw) * imu.
//
// - Acquire: no pose yet. Any two blobs of one camera and any two LEDs close to each other give the position and the
//   heading in closed form, the tilt being the IMU's (two rays fix the plane the LEDs' offset lies in: one equation in the
//   heading, then the two depths); each candidate is scored by the LEDs it explains in every camera, the best refined.
// - Track: a pose predicted from the last one: each LED facing a camera is matched to the nearest blob, then the pose
//   refined (Gauss-Newton on the rays' angles, the IMU's tilt as a soft constraint).
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#ifndef M_PI // not in strict C++17 (MinGW's -std=c++17 leaves it out: the Windows unit tests)
#define M_PI 3.14159265358979323846
#endif

#include <algorithm>
#include <vector>

namespace q1opt {

struct V3
{
	double x = 0, y = 0, z = 0;
	V3() = default;
	V3(double a, double b, double c) : x(a), y(b), z(c) {}
	V3 operator+(const V3 &o) const { return {x + o.x, y + o.y, z + o.z}; }
	V3 operator-(const V3 &o) const { return {x - o.x, y - o.y, z - o.z}; }
	V3 operator*(double s) const { return {x * s, y * s, z * s}; }
	double Dot(const V3 &o) const { return x * o.x + y * o.y + z * o.z; }
	V3 Cross(const V3 &o) const { return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x}; }
	double Norm() const { return sqrt(Dot(*this)); }
	V3 Unit() const
	{
		double n = Norm();
		return n > 1e-12 ? *this * (1 / n) : V3();
	}
};

struct M3
{
	double m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
	V3 operator*(const V3 &v) const
	{
		return {m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
		        m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z};
	}
	M3 operator*(const M3 &o) const
	{
		M3 r;
		for (int i = 0; i < 3; i++)
			for (int j = 0; j < 3; j++)
				r.m[i][j] = m[i][0] * o.m[0][j] + m[i][1] * o.m[1][j] + m[i][2] * o.m[2][j];
		return r;
	}
	M3 T() const
	{
		M3 r;
		for (int i = 0; i < 3; i++)
			for (int j = 0; j < 3; j++)
				r.m[i][j] = m[j][i];
		return r;
	}
};

//! rotation of `angle` radians about the world's up (+y)
inline M3 RotY(double angle)
{
	M3 r;
	double c = cos(angle), s = sin(angle);
	r.m[0][0] = c, r.m[0][2] = s, r.m[2][0] = -s, r.m[2][2] = c;
	return r;
}

//! rotation by a rotation vector (axis * angle), Rodrigues
inline M3 Exp(const V3 &w)
{
	double th = w.Norm();
	M3 r;
	if (th < 1e-12)
		return r;
	V3 k = w * (1 / th);
	double c = cos(th), s = sin(th), v = 1 - c;
	r.m[0][0] = c + k.x * k.x * v, r.m[0][1] = k.x * k.y * v - k.z * s, r.m[0][2] = k.x * k.z * v + k.y * s;
	r.m[1][0] = k.y * k.x * v + k.z * s, r.m[1][1] = c + k.y * k.y * v, r.m[1][2] = k.y * k.z * v - k.x * s;
	r.m[2][0] = k.z * k.x * v - k.y * s, r.m[2][1] = k.z * k.y * v + k.x * s, r.m[2][2] = c + k.z * k.z * v;
	return r;
}

//! the angle (radians) of the rotation a^T b
inline double AngleBetween(const M3 &a, const M3 &b)
{
	M3 d = a.T() * b;
	double c = (d.m[0][0] + d.m[1][1] + d.m[2][2] - 1) / 2;
	return acos(std::max(-1.0, std::min(1.0, c)));
}

//! rotation from a unit quaternion w, x, y, z
inline M3 FromQuat(const double q[4])
{
	double w = q[0], x = q[1], y = q[2], z = q[3];
	M3 r;
	r.m[0][0] = 1 - 2 * (y * y + z * z), r.m[0][1] = 2 * (x * y - w * z), r.m[0][2] = 2 * (x * z + w * y);
	r.m[1][0] = 2 * (x * y + w * z), r.m[1][1] = 1 - 2 * (x * x + z * z), r.m[1][2] = 2 * (y * z - w * x);
	r.m[2][0] = 2 * (x * z - w * y), r.m[2][1] = 2 * (y * z + w * x), r.m[2][2] = 1 - 2 * (x * x + y * y);
	return r;
}

//! the heading of a rotation: the angle about +y that takes its forward (-z) to where it points, seen from above
inline double Heading(const M3 &r)
{
	V3 f = r * V3(0, 0, -1);
	return atan2(-f.x, -f.z);
}

//! the rotation about the world's up that takes b to a (a = Ry(yaw) b when they differ by a heading only): well defined
//! also when the controller points up, where the heading of its forward is not
inline double YawBetween(const M3 &a, const M3 &b)
{
	M3 d = a * b.T();
	return atan2(d.m[0][2] - d.m[2][0], d.m[0][0] + d.m[2][2]);
}

// --- Cameras ------------------------------------------------------------------------------------------------------

//! A tracking camera: Fisheye62 (as camera.cpp's CamModel) and its place in the head (DeviceFromCamera, OpenCV axes:
//! x right, y down, z forward), on the raw (unrotated) 640 x 480 image.
struct Camera
{
	double f = 191, cx = 319.5, cy = 239.5;
	double k[6] = {0.29, 0, -0.15, 0.09, -0.02, 0}, p[2] = {0, 0};
	M3 R;     //!< head from camera rotation
	V3 t;     //!< camera centre in the head, metres
	int w = 640, h = 480;

	bool Project(const V3 &d, double &px, double &py) const
	{
		double r = sqrt(d.x * d.x + d.y * d.y);
		double th = atan2(r, d.z);
		if (th > 1.45) // ~83 degrees: past the lens' useful field
			return false;
		double u, v;
		Distort(th, r > 1e-12 ? d.x / r : 0, r > 1e-12 ? d.y / r : 0, u, v);
		px = f * u + cx, py = f * v + cy;
		return px >= 0 && py >= 0 && px < w && py < h;
	}
	//! pixel -> unit ray in the camera (inverse of Project: the tangential part by fixed point, theta by bisection)
	V3 Unproject(double px, double py) const
	{
		double ut = (px - cx) / f, vt = (py - cy) / f, u = ut, v = vt;
		for (int i = 0; i < 8; i++) {
			double r2 = u * u + v * v;
			u = ut - (2 * p[0] * u * v + p[1] * (r2 + 2 * u * u));
			v = vt - (2 * p[1] * u * v + p[0] * (r2 + 2 * v * v));
		}
		double thd = sqrt(u * u + v * v);
		if (thd < 1e-12)
			return {0, 0, 1};
		// theta * poly(theta) grows with theta over the lens' field: bisection (Newton from thd strayed past ~70 degrees)
		double lo = 0, hi = 1.6;
		for (int i = 0; i < 48; i++) {
			double th = (lo + hi) / 2, t2 = th * th, poly = 1, tp = 1;
			for (int j = 0; j < 6; j++) {
				tp *= t2;
				poly += k[j] * tp;
			}
			(th * poly < thd ? lo : hi) = th;
		}
		double th = (lo + hi) / 2;
		double s = sin(th) / thd;
		return V3(u * s, v * s, cos(th));
	}

private:
	void Distort(double th, double cphi, double sphi, double &ut, double &vt) const
	{
		double t2 = th * th, poly = 1, tp = 1;
		for (int i = 0; i < 6; i++) {
			tp *= t2;
			poly += k[i] * tp;
		}
		double thd = th * poly, u = thd * cphi, v = thd * sphi, r2 = u * u + v * v;
		ut = u + 2 * p[0] * u * v + p[1] * (r2 + 2 * u * u);
		vt = v + 2 * p[1] * u * v + p[0] * (r2 + 2 * v * v);
	}
};

// --- Blobs ----------------------------------------------------------------------------------------------------------

struct Blob
{
	double x = 0, y = 0; //!< centroid (pixel centres at integers), weighted by the brightness above the threshold
	int area = 0, peak = 0;
	double sum = 0; //!< the brightness above the threshold, summed (how much of the LED's flash the exposure caught)
};

//! The bright spots of an 8-bit image: 8-connected pixels >= thr; spots larger than maxArea (a lamp, a window) are left
//! out. Two passes over runs of bright pixels: cheap on the CONTROLLER frames, which are black but for the LEDs.
inline void FindBlobs(const uint8_t *img, int w, int h, int stride, int thr, int maxArea, std::vector<Blob> &out)
{
	out.clear();
	struct Run
	{
		int y, x0, x1, label;
	};
	std::vector<Run> runs;
	std::vector<int> parent;
	auto find = [&](int a) {
		while (parent[a] != a)
			a = parent[a] = parent[parent[a]];
		return a;
	};
	size_t prevBegin = 0, prevEnd = 0;
	for (int y = 0; y < h; y++) {
		const uint8_t *row = img + (size_t)y * stride;
		size_t curBegin = runs.size();
		for (int x = 0; x < w;) {
			// 8 dark pixels at a time (thr >= 64: a pixel under 64 has its two top bits clear); the CONTROLLER frames are
			// black but for the LEDs
			if (thr >= 64 && !(x & 7) && x + 8 <= w) {
				uint64_t v;
				memcpy(&v, row + x, 8);
				if (!(v & 0xC0C0C0C0C0C0C0C0ull)) {
					x += 8;
					continue;
				}
			}
			if (row[x] < thr) {
				x++;
				continue;
			}
			int x0 = x;
			while (x < w && row[x] >= thr)
				x++;
			int label = (int)parent.size();
			parent.push_back(label);
			// 8-connected with the runs of the row above
			for (size_t i = prevBegin; i < prevEnd; i++)
				if (runs[i].x0 <= x && runs[i].x1 >= x0 - 1) {
					int a = find(runs[i].label), b = find(label);
					if (a != b)
						parent[std::max(a, b)] = std::min(a, b);
				}
			runs.push_back({y, x0, x - 1, label});
		}
		prevBegin = curBegin, prevEnd = runs.size();
	}
	if (runs.empty())
		return;
	struct Acc
	{
		double sx = 0, sy = 0, sw = 0;
		int area = 0, peak = 0;
	};
	std::vector<Acc> acc(parent.size());
	for (const Run &r : runs) {
		Acc &a = acc[find(r.label)];
		const uint8_t *row = img + (size_t)r.y * stride;
		for (int x = r.x0; x <= r.x1; x++) {
			double wgt = row[x] - thr + 1;
			a.sx += wgt * x, a.sy += wgt * r.y, a.sw += wgt;
			a.area++;
			a.peak = std::max<int>(a.peak, row[x]);
		}
	}
	for (size_t i = 0; i < acc.size(); i++)
		if (acc[i].area && find((int)i) == (int)i && acc[i].area <= maxArea)
			out.push_back(Blob{acc[i].sx / acc[i].sw, acc[i].sy / acc[i].sw, acc[i].area, acc[i].peak, acc[i].sw});
}

// --- The constellation ------------------------------------------------------------------------------------------------

struct Led
{
	V3 pos, normal; //!< body frame (OpenXR axes), metres; normal unit
};

//! The configuration's LEDs are in the controller's WMR axes (x right, y down, z forward): OpenXR's are y and z negated.
inline Led LedFromWmr(const double pos[3], const double normal[3])
{
	Led l;
	l.pos = V3(pos[0], -pos[1], -pos[2]);
	l.normal = V3(normal[0], -normal[1], -normal[2]).Unit();
	return l;
}

//! One camera's view of a frame: its centre and the blobs' rays, in the world (head pose at the capture applied).
struct View
{
	V3 centre;
	M3 worldFromCam;
	const Camera *cam = nullptr; //!< for which LEDs fall inside the image (all count when null)
	double f = 191; //!< pixels per radian near the centre: residuals in pixels
	std::vector<V3> rays;
	std::vector<Blob> blobs;
	std::vector<int> owner; //!< per blob: -1, or the controller that took it
};

struct Pose
{
	M3 R;
	V3 p;
};

struct Match
{
	int view, blob, led;
};

struct Params
{
	double facing = 0.15;      //!< a LED counts as seen when cos(its normal, the direction to the camera) is above this
	//! a blob within this many pixels of a LED's projection explains it: well under the LEDs' spacing (1-2 cm apart, ~5 px
	//! at 50 cm), or a pose a LED off fits too
	double matchPx = 2.0;
	double acquirePx = 3.0;    //!< the same for an acquisition candidate (its tilt is the IMU's, not refined yet)
	double trackPx = 8;        //!< search radius when tracking (motion since the last pose), nearest pairs first
	double pairMaxM = 0.06;    //!< LED pairs further apart than this are not tried at acquisition
	double minDepth = 0.08, maxDepth = 2.0;
	int minInliers = 5;        //!< a pose needs this many LEDs explained
	double minSeenFrac = 0.7;  //!< a search: and this share of the LEDs it puts in front of a camera, facing it by more than:
	double facingExpected = 0.45; //!< (a LED seen nearly edge-on may not show: it does not count as missing)
	//! a search's pose explaining this share of the LEDs likely to show (Likely) but not minSeenFrac of those facing a
	//! camera: Result::maybe, to be confirmed by the next frame set (Tracker)
	double searchLikelyFrac = 0.6;
	int candidates = 6;        //!< acquisition: the best candidates refined
	double maxRmsPx = 1.0;
	//! Tracking from a good prediction accepts less: the hand holding the controller hides LEDs, and the head pose at the
	//! capture and the cameras' calibration are not perfect (2026-12-18, first real controllers: lost every few seconds
	//! with the acquisition's limits)
	int trackMinInliers = 4;
	//! Tracking: this share of the LEDs the pose puts in front of a camera, each counted by how likely it shows at its
	//! angle (Likely, LedVisibility). Until 2026-12-19 every LED facing a camera within 63 degrees counted as one (0.35,
	//! and 0.25 from a sure prediction): a controller turned so that its LEDs face the cameras at 40-60 degrees (half of
	//! those show) fell under it while it turned from one set of LEDs to the next (user, worn: "it holds while it tracks
	//! the same LEDs, it drops as soon as it switches"). TestTurningLedSets (half a turn, a hand hiding half the LEDs,
	//! the prediction sure to 2 cm): found in 52 of 70 frame sets, 35 before. On six recordings replayed (wmr_replay):
	//! 10776 -> 10893 fixes, refused by the IMU 247 -> 207. A search keeps the count of all the LEDs facing a camera:
	//! by the weighted one (all of it) a hand hiding 40 % kept it from finding the controller at all; the recordings
	//! had fewer false poses that way but fewer searches found, to weigh with the first acquisition (docs).
	double trackMinSeenFrac = 0.4, trackMaxRmsPx = 2.0;
	//! From the position filter's prediction when it is sure to a centimetre: a quarter of the LEDs expected (2026-12-18,
	//! two recordings replayed: the hand and the ring hide more than the normals tell; 0.35 -> 0.25: 2860 -> 3651
	//! fixes, jumps over 4 cm between frame sets 46 -> 64, about as many per fix; 0.15: refused by the IMU twice as
	//! often, fewer fixes). Not from the last fix's velocity alone: a pose a LED along fitted then (TestFastWithPrediction)
	double trackMinSeenFracPredicted = 0.3; //!< (of Likely since 2026-12-19, as above)
	double trackPredictedSigma = 0.01;
	//! pixels per radian of tilt and heading away from the prediction, while tracking: the IMU's rotation over one frame
	//! set is good to a fraction of a degree, a pose one LED off needs a few degrees
	double trackTiltWeight = 150, trackYawWeight = 150;
	double tiltWeight = 40;    //!< pixels per radian of tilt away from the IMU's (soft prior)
	double yawWeight = 0;      //!< pixels per radian of heading away from the prior (0 at acquisition)
	//! A pose is refused this far (radians) from the IMU's tilt, or, when the heading is known (tracking, a search with
	//! a hint), from it: the LEDs are on a ring, and the ring turned about its axis by a few LEDs fits the blobs nearly
	//! as well (synthetic, 2026-12-18: 94 degrees off, 19 of 22 LEDs at 0.97 px), but its tilt is then far from the
	//! IMU's (the ring's axis leans). The IMU's tilt is good to a degree or two, its heading drifts slowly.
	double maxTilt = 0.12, maxYaw = 0.15;
};

struct Result
{
	bool ok = false;
	Pose pose;
	int inliers = 0, expected = 0;
	double likely = 0; //!< the LEDs expected, each weighted by how likely it shows at its angle (LedVisibility)
	//! a search: not ok, but explaining Params::searchLikelyFrac of the likely LEDs: taken once the next frame set
	//! tracks it (Tracker)
	bool maybe = false;
	double rmsPx = 0;
	double tiltErr = 0, yawErr = 0; //!< radians from the IMU's tilt and from the heading prior (yawErr: when it counts)
	std::vector<Match> matches;
};

//! the angle between the up directions two orientations give the body
inline double TiltBetween(const M3 &a, const M3 &b)
{
	const V3 u = a.T() * V3(0, 1, 0), w = b.T() * V3(0, 1, 0);
	return atan2(u.Cross(w).Norm(), u.Dot(w));
}

//! the LED's direction from a camera, or false when it faces away
inline bool Facing(const Pose &P, const Led &l, const V3 &centre, double facing, V3 &x, V3 &dir)
{
	x = P.p + P.R * l.pos;
	V3 to = centre - x;
	double d = to.Norm();
	if (d < 1e-6)
		return false;
	dir = to * (-1 / d); // camera -> LED
	return (P.R * l.normal).Dot(to) / d > facing;
}

//! angle (radians) between two unit rays
inline double RayAngle(const V3 &a, const V3 &b)
{
	return atan2(a.Cross(b).Norm(), a.Dot(b));
}

//! Matches each LED facing a camera to the nearest free blob within radiusPx (each blob once: nearest pairs first).
inline void MatchLeds(const Pose &P, const std::vector<Led> &leds, const std::vector<View> &views, double radiusPx,
                      double facing, std::vector<Match> &out)
{
	out.clear();
	struct Cand
	{
		double px;
		Match m;
	};
	std::vector<Cand> cand;
	for (size_t v = 0; v < views.size(); v++) {
		const View &vw = views[v];
		for (size_t i = 0; i < leds.size(); i++) {
			V3 x, dir;
			if (!Facing(P, leds[i], vw.centre, facing, x, dir))
				continue;
			for (size_t b = 0; b < vw.rays.size(); b++) {
				if (!vw.owner.empty() && vw.owner[b] >= 0)
					continue;
				double px = RayAngle(dir, vw.rays[b]) * vw.f;
				if (px < radiusPx)
					cand.push_back({px, Match{(int)v, (int)b, (int)i}});
			}
		}
	}
	std::sort(cand.begin(), cand.end(), [](const Cand &a, const Cand &b) { return a.px < b.px; });
	std::vector<std::vector<char>> blobUsed(views.size());
	for (size_t v = 0; v < views.size(); v++)
		blobUsed[v].assign(views[v].rays.size(), 0);
	std::vector<char> ledUsed(leds.size() * views.size(), 0);
	for (const Cand &c : cand) {
		char &bu = blobUsed[c.m.view][c.m.blob];
		char &lu = ledUsed[c.m.view * leds.size() + c.m.led];
		if (bu || lu)
			continue;
		bu = lu = 1;
		out.push_back(c.m);
	}
}

//! Solves a small symmetric system A x = b (n <= 6) by Cholesky with a little damping; false if singular.
inline bool SolveSym(double A[6][6], double b[6], int n, double x[6])
{
	double L[6][6] = {};
	for (int i = 0; i < n; i++)
		for (int j = 0; j <= i; j++) {
			double s = A[i][j];
			for (int k = 0; k < j; k++)
				s -= L[i][k] * L[j][k];
			if (i == j) {
				if (s <= 1e-12)
					return false;
				L[i][i] = sqrt(s);
			} else {
				L[i][j] = s / L[j][j];
			}
		}
	double y[6];
	for (int i = 0; i < n; i++) {
		double s = b[i];
		for (int k = 0; k < i; k++)
			s -= L[i][k] * y[k];
		y[i] = s / L[i][i];
	}
	for (int i = n - 1; i >= 0; i--) {
		double s = y[i];
		for (int k = i + 1; k < n; k++)
			s -= L[k][i] * x[k];
		x[i] = s / L[i][i];
	}
	return true;
}

//! Gauss-Newton on the matched rays' angles (pixels), with the IMU's tilt (and optionally its heading) as soft priors.
//! prior: the orientation the IMU suggests (its heading counts only with yawWeight > 0). Returns the RMS in pixels.
inline double Refine(Pose &P, const std::vector<Led> &leds, const std::vector<View> &views, const std::vector<Match> &m,
                     const M3 &prior, const Params &prm, int iterations = 6)
{
	for (int it = 0; it < iterations; it++) {
		double A[6][6] = {}, g[6] = {};
		auto add = [&](const double J[6], double r) {
			for (int i = 0; i < 6; i++) {
				g[i] += J[i] * r;
				for (int j = 0; j < 6; j++)
					A[i][j] += J[i] * J[j];
			}
		};
		for (const Match &mm : m) {
			const View &vw = views[mm.view];
			const Led &l = leds[mm.led];
			V3 rl = P.R * l.pos, x = P.p + rl, to = x - vw.centre;
			double dist = to.Norm();
			V3 d = to * (1 / dist), b = vw.rays[mm.blob];
			// residual: the LED's ray minus the blob's, in the blob ray's tangent plane (two axes), in pixels
			V3 e1 = b.Cross(fabs(b.y) < 0.9 ? V3(0, 1, 0) : V3(1, 0, 0)).Unit(), e2 = b.Cross(e1);
			for (const V3 &e : {e1, e2}) {
				double r = vw.f * e.Dot(d);
				// d(d)/dX = (I - d d^T) / dist; dX/dp = I; dX/dw = -[rl]x (left perturbation R <- Exp(w) R)
				V3 gx = (e - d * e.Dot(d)) * (vw.f / dist);
				V3 gw = rl.Cross(gx); // gx . (w x rl) = w . (rl x gx)
				double J[6] = {gw.x, gw.y, gw.z, gx.x, gx.y, gx.z};
				add(J, r);
			}
		}
		// tilt prior: the body vector the IMU says points up (a = prior^T up) points up. With R <- Exp(w) R, c = R a moves by
		// w x c: residuals on c's world x and z, d(w x c)/dw rows x = (0, c.z, -c.y) and z = (c.y, -c.x, 0)
		{
			V3 c = P.R * (prior.T() * V3(0, 1, 0));
			double Jx[6] = {0, prm.tiltWeight * c.z, -prm.tiltWeight * c.y, 0, 0, 0};
			double Jz[6] = {prm.tiltWeight * c.y, -prm.tiltWeight * c.x, 0, 0, 0, 0};
			add(Jx, prm.tiltWeight * c.x);
			add(Jz, prm.tiltWeight * c.z);
		}
		// heading prior: a small rotation w.y about the world's up turns the heading by w.y
		if (prm.yawWeight > 0) {
			double dy = YawBetween(P.R, prior);
			double J[6] = {0, prm.yawWeight, 0, 0, 0, 0};
			add(J, prm.yawWeight * dy);
		}
		for (int i = 0; i < 6; i++)
			A[i][i] += 1e-6 + 1e-3 * A[i][i];
		double x[6], neg[6];
		for (int i = 0; i < 6; i++)
			neg[i] = -g[i];
		if (!SolveSym(A, neg, 6, x))
			break;
		P.R = Exp(V3(x[0], x[1], x[2])) * P.R;
		P.p = P.p + V3(x[3], x[4], x[5]);
		if (fabs(x[0]) + fabs(x[1]) + fabs(x[2]) < 1e-6 && fabs(x[3]) + fabs(x[4]) + fabs(x[5]) < 1e-6)
			break;
	}
	// the final RMS of the rays alone
	double sq = 0;
	for (const Match &mm : m) {
		const View &vw = views[mm.view];
		V3 d = (P.p + P.R * leds[mm.led].pos - vw.centre).Unit();
		double a = RayAngle(d, vw.rays[mm.blob]) * vw.f;
		sq += a * a;
	}
	return m.empty() ? 0 : sqrt(sq / m.size());
}

//! How many LEDs a pose puts in front of a camera and inside its image.
inline int Expected(const Pose &P, const std::vector<Led> &leds, const std::vector<View> &views, double facing)
{
	int n = 0;
	for (const View &vw : views)
		for (const Led &l : leds) {
			V3 x, dir;
			if (!Facing(P, l, vw.centre, facing, x, dir))
				continue;
			double px, py;
			if (!vw.cam || vw.cam->Project(vw.worldFromCam.T() * dir, px, py))
				n++;
		}
	return n;
}

//! How likely a LED shows in a camera, from the angle between its normal and the direction to the camera (its cosine).
//! Measured 2026-12-19 on five recordings (tools/headset-dev/wmr_replay.cpp --vis: every LED the fixes of 8 LEDs or
//! more put in a camera's image, 370,000): matched 95 % within 10 degrees of the normal, 81 % at 20-30, 63 % at 30-40,
//! 50 % at 40-50, 47 % at 50-60, 38 % at 60-70, 24 % at 70-80, 2 % past 80; the missing ones had no blob within 5 px
//! (the LED's own cone, the ring and the hand hiding it), not a blob a little off.
inline double LedVisibility(double cosAngle)
{
	static const double kP[10] = {0.95, 0.885, 0.81, 0.63, 0.50, 0.47, 0.38, 0.24, 0.02, 0};
	const double a = acos(std::max(-1.0, std::min(1.0, cosAngle))) * 180 / M_PI / 10 - 0.5; // bin centres
	if (a <= 0)
		return kP[0];
	const int i = (int)a;
	if (i >= 9)
		return 0;
	return kP[i] + (kP[i + 1] - kP[i]) * (a - i);
}

//! The LEDs a pose puts in front of a camera and inside its image, each counted by its LedVisibility.
inline double Likely(const Pose &P, const std::vector<Led> &leds, const std::vector<View> &views)
{
	double n = 0;
	for (const View &vw : views)
		for (const Led &l : leds) {
			V3 x, dir;
			if (!Facing(P, l, vw.centre, 0, x, dir))
				continue;
			double px, py;
			if (vw.cam && !vw.cam->Project(vw.worldFromCam.T() * dir, px, py))
				continue;
			const V3 to = vw.centre - x;
			n += LedVisibility((P.R * l.normal).Dot(to) / to.Norm());
		}
	return n;
}

//! Match, refine, match again with the refined pose, refine: the pose and how well it explains the blobs.
inline Result Fit(const Pose &start, const std::vector<Led> &leds, const std::vector<View> &views, const M3 &prior,
                  const Params &prm, double radiusPx, bool tracking = false)
{
	Result r;
	r.pose = start;
	// coarse to fine: nearest pairs within the search radius, then half of it, then the final radius
	for (double radius : {radiusPx, radiusPx / 2}) {
		if (radius <= prm.matchPx)
			continue;
		MatchLeds(r.pose, leds, views, radius, prm.facing, r.matches);
		if ((int)r.matches.size() < 3)
			return r;
		Refine(r.pose, leds, views, r.matches, prior, prm);
	}
	MatchLeds(r.pose, leds, views, prm.matchPx, prm.facing, r.matches);
	if ((int)r.matches.size() < 3)
		return r;
	r.rmsPx = Refine(r.pose, leds, views, r.matches, prior, prm);
	r.inliers = (int)r.matches.size();
	r.expected = Expected(r.pose, leds, views, prm.facingExpected);
	r.likely = Likely(r.pose, leds, views);
	r.tiltErr = TiltBetween(r.pose.R, prior);
	r.yawErr = prm.yawWeight > 0 ? fabs(YawBetween(r.pose.R, prior)) : 0;
	if (tracking)
		r.ok = r.inliers >= prm.trackMinInliers && r.rmsPx <= prm.trackMaxRmsPx && r.inliers >= prm.trackMinSeenFrac * r.likely;
	else {
		const bool basic = r.inliers >= prm.minInliers && r.rmsPx <= prm.maxRmsPx && r.tiltErr <= prm.maxTilt &&
		                   r.yawErr <= prm.maxYaw;
		r.ok = basic && r.inliers >= prm.minSeenFrac * r.expected;
		r.maybe = basic && !r.ok && r.inliers >= prm.searchLikelyFrac * r.likely;
	}
	r.ok = r.ok && r.tiltErr <= prm.maxTilt && r.yawErr <= prm.maxYaw;
	return r;
}

//! How many LEDs a candidate pose explains (within matchPx), stopping early past `enough`.
inline int CountExplained(const Pose &P, const std::vector<Led> &leds, const std::vector<View> &views, double matchPx,
                          double facing)
{
	int n = 0;
	for (const View &vw : views) {
		const double lim = matchPx / vw.f;
		for (const Led &l : leds) {
			V3 x, dir;
			if (!Facing(P, l, vw.centre, facing, x, dir))
				continue;
			for (size_t b = 0; b < vw.rays.size(); b++) {
				if (!vw.owner.empty() && vw.owner[b] >= 0)
					continue;
				V3 c = dir.Cross(vw.rays[b]);
				if (c.Dot(c) < lim * lim && dir.Dot(vw.rays[b]) > 0) {
					n++;
					break;
				}
			}
		}
	}
	return n;
}

//! The pose from nothing but the IMU's tilt: two blobs of one camera, two LEDs, the heading and the depths in closed
//! form; the candidate explaining most LEDs is refined. imu: the IMU's orientation (heading arbitrary). With a
//! heading hint (the last fix's: the IMU's heading drifts only slowly), only headings within yawTol of it are tried:
//! fewer candidates (time), and fewer ways for other lights to pass for the controller.
inline Result Acquire(const M3 &imu, const std::vector<Led> &leds, const std::vector<View> &views, const Params &prm,
                      const double *yawHint = nullptr, double yawTol = M_PI)
{
	// LED pairs: close together and able to face one camera at once
	struct Pair
	{
		int i, j;
	};
	std::vector<Pair> pairs;
	for (size_t i = 0; i < leds.size(); i++)
		for (size_t j = 0; j < leds.size(); j++)
			if (i != j && (leds[i].pos - leds[j].pos).Norm() < prm.pairMaxM && leds[i].normal.Dot(leds[j].normal) > 0.2)
				pairs.push_back({(int)i, (int)j});
	struct Cand
	{
		int count;
		Pose pose;
	};
	std::vector<Cand> top; // the best few, most explained first
	for (size_t v = 0; v < views.size(); v++) {
		const View &vw = views[v];
		const size_t nb = vw.rays.size();
		for (size_t a = 0; a < nb; a++) {
			if (!vw.owner.empty() && vw.owner[a] >= 0)
				continue;
			for (size_t b = a + 1; b < nb; b++) {
				if (!vw.owner.empty() && vw.owner[b] >= 0)
					continue;
				const V3 &ra = vw.rays[a], &rb = vw.rays[b];
				double sep = RayAngle(ra, rb);
				// LEDs 1-6 cm apart, 8 cm to 2 m away
				if (sep > prm.pairMaxM / prm.minDepth || sep < 0.002 / prm.maxDepth)
					continue;
				V3 n = ra.Cross(rb).Unit();
				for (const Pair &pr : pairs) {
					// the offset between the LEDs, D = Ry(yaw) * imu * (Lj - Li), lies in the rays' plane: n . D = 0
					V3 off = imu * (leds[pr.j].pos - leds[pr.i].pos);
					// n . Ry(yaw) off = A cos + B sin + C
					double A = n.x * off.x + n.z * off.z, B = n.x * off.z - n.z * off.x, C = n.y * off.y;
					double rr = sqrt(A * A + B * B);
					if (rr < 1e-9 || fabs(C) > rr)
						continue;
					double phi = atan2(B, A), dlt = acos(-C / rr);
					for (double yaw : {phi + dlt, phi - dlt}) {
						if (yawHint && fabs(remainder(yaw - *yawHint, 2 * M_PI)) > yawTol)
							continue;
						M3 R = RotY(yaw) * imu;
						V3 D = R * (leds[pr.j].pos - leds[pr.i].pos);
						// sb rb - sa ra = D (in the plane): least squares for sa, sb
						double raa = ra.Dot(ra), rbb = rb.Dot(rb), rab = ra.Dot(rb);
						double da = D.Dot(ra), db = D.Dot(rb), det = raa * rbb - rab * rab;
						if (fabs(det) < 1e-12)
							continue;
						// minimise |sb rb - sa ra - D|^2
						double sa = (-da * rbb + db * rab) / det, sb = (db * raa - da * rab) / det;
						if (sa < prm.minDepth || sb < prm.minDepth || sa > prm.maxDepth || sb > prm.maxDepth)
							continue;
						Pose P;
						P.R = R;
						P.p = vw.centre + ra * sa - R * leds[pr.i].pos;
						// both LEDs must face the camera
						V3 x, dir;
						if (!Facing(P, leds[pr.i], vw.centre, prm.facing, x, dir) ||
						    !Facing(P, leds[pr.j], vw.centre, prm.facing, x, dir))
							continue;
						int c = CountExplained(P, leds, views, prm.acquirePx, prm.facing);
						if (c < 3 || ((int)top.size() == prm.candidates && c <= top.back().count))
							continue;
						// one candidate per pose: the same pose comes from other pairs
						bool dup = false;
						for (Cand &t : top)
							if ((t.pose.p - P.p).Norm() < 0.01 && AngleBetween(t.pose.R, P.R) < 0.05) {
								dup = true;
								if (c > t.count)
									t = Cand{c, P};
								break;
							}
						if (!dup) {
							if ((int)top.size() == prm.candidates)
								top.pop_back();
							top.push_back(Cand{c, P});
						}
						std::sort(top.begin(), top.end(), [](const Cand &x, const Cand &y) { return x.count > y.count; });
					}
				}
			}
		}
	}
	Params p2 = prm;
	p2.yawWeight = 0;
	Result best;
	for (const Cand &c : top) {
		Result r = Fit(c.pose, leds, views, imu, p2, prm.acquirePx);
		// with a hint, the refined heading too must stay within it
		if (r.ok && yawHint && fabs(remainder(YawBetween(r.pose.R, imu) - *yawHint, 2 * M_PI)) > yawTol + 0.05)
			r.ok = false;
		if (r.maybe && yawHint && fabs(remainder(YawBetween(r.pose.R, imu) - *yawHint, 2 * M_PI)) > yawTol + 0.05)
			r.maybe = false;
		// an ok pose first, then a maybe, then the most LEDs
		auto rank = [](const Result &x) { return x.ok ? 2 : x.maybe ? 1 : 0; };
		if (rank(r) > rank(best) || (rank(r) == rank(best) && (r.inliers > best.inliers ||
		                                                       (r.inliers == best.inliers && r.rmsPx < best.rmsPx))))
			best = r; // a failed try is kept for the diagnostics
	}
	return best;
}

//! From a predicted pose (the IMU's orientation, the position carried forward): the orientation is good, the position
//! may be a LED's spacing off, where nearest-blob matching locks a LED too far. So first the shifts that put one predicted
//! LED on a blob near it are scored by the LEDs they explain, the best few refined.
inline Result Track(const Pose &predicted, const M3 &prior, const std::vector<Led> &leds, const std::vector<View> &views,
                    const Params &prm)
{
	struct Cand
	{
		int count;
		Pose pose;
	};
	std::vector<Cand> top{{CountExplained(predicted, leds, views, prm.acquirePx, prm.facing), predicted}};
	for (const View &vw : views) {
		const double lim = prm.trackPx / vw.f;
		for (const Led &l : leds) {
			V3 x, dir;
			if (!Facing(predicted, l, vw.centre, prm.facing, x, dir))
				continue;
			const double dist = (x - vw.centre).Norm();
			for (size_t b = 0; b < vw.rays.size(); b++) {
				if (!vw.owner.empty() && vw.owner[b] >= 0)
					continue;
				V3 c = dir.Cross(vw.rays[b]);
				if (c.Dot(c) > lim * lim || dir.Dot(vw.rays[b]) <= 0)
					continue;
				Pose P = predicted;
				P.p = P.p + (vw.rays[b] - dir) * dist; // the LED onto the blob's ray, same distance
				// the same shift comes from every LED that moved with it
				bool dup = false;
				for (const Cand &t : top)
					dup |= (t.pose.p - P.p).Norm() < 0.002;
				if (dup)
					continue;
				int n = CountExplained(P, leds, views, prm.acquirePx, prm.facing);
				if ((int)top.size() < prm.candidates || n > top.back().count) {
					if ((int)top.size() == prm.candidates)
						top.pop_back();
					top.push_back(Cand{n, P});
					std::sort(top.begin(), top.end(), [](const Cand &x, const Cand &y) { return x.count > y.count; });
				}
			}
		}
	}
	// the heading is known too while tracking (the last fix's on the IMU): a pose one LED along the ring, turned a few
	// degrees, fitted the blobs nearly as well (synthetic: 18 mm and 5 degrees off at 1.3 px); and a shift onto a
	// neighbouring LED's blob, the depth making up for it, explained 18 of 23 LEDs 2 cm off: the best few shifts are each
	// refined, the one explaining more LEDs (then the smaller RMS) kept
	Params p2 = prm;
	p2.yawWeight = prm.trackYawWeight;
	p2.tiltWeight = prm.trackTiltWeight;
	Result best;
	for (const Cand &c : top) {
		Result r = Fit(c.pose, leds, views, prior, p2, prm.acquirePx, true);
		if (r.ok && (!best.ok || r.inliers > best.inliers || (r.inliers == best.inliers && r.rmsPx < best.rmsPx)))
			best = r;
		else if (!best.ok && r.inliers > best.inliers)
			best = r; // a failed try, for the diagnostics
	}
	return best;
}

} // namespace q1opt
