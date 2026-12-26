// wmr_optical.h: a WMR controller's pose from its LEDs in the Quest's CONTROLLER frames (docs/wmr-controllers.md, "Our own
// tracker"). Written on the recipe of Microsoft's driver (MotionControllerSystem.dll: its settings and its order of work,
// read, none of its code). Pure math, no SteamVR; test_wmr_track.cpp checks it on synthetic frames.
//
// Frames: "world" is SteamVR's raw tracking space (y up); a camera's rays are put there with the head pose at the frame's
// capture. A controller's pose is its body frame (OpenXR axes, origin at its IMU, ~11 cm behind the LED ring) in the
// world. The IMU knows the controller's tilt (gravity) but not its heading: world = Ry(heading) * imu.
//
// - Search: no pose yet. Any two blobs of one camera and any two LEDs close to each other give the position and the
//   heading in closed form, the tilt being the IMU's; each candidate is scored by the LEDs it explains in every camera,
//   the best refined. (Microsoft's deep search takes three blobs and checks a fourth: it does not use the tilt.)
// - Track: a pose predicted from the IMU: the shifts that put a LED on a blob near it are scored the same way (its
//   translational search), the best refined.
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

//! the rotation vector (axis * angle) of a rotation
inline V3 Log(const M3 &r)
{
	const V3 v((r.m[2][1] - r.m[1][2]) / 2, (r.m[0][2] - r.m[2][0]) / 2, (r.m[1][0] - r.m[0][1]) / 2);
	const double s = v.Norm(), c = (r.m[0][0] + r.m[1][1] + r.m[2][2] - 1) / 2;
	return s < 1e-9 ? v : v * (atan2(s, c) / s);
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

// --- The LEDs ---------------------------------------------------------------------------------------------------------

struct Led
{
	V3 pos, normal; //!< body frame (OpenXR axes), metres; normal unit
	//! on the ring's inner face (SetRing): hidden where the ring's own wall is in the way, a cone about the body's z
	//! through `ring`, of radius wall0 + wall1 * height, from hMin to hMax
	bool inner = false;
	V3 ring;
	double wall0 = 0, wall1 = 0, hMin = -0.011, hMax = 0.013;
	//! whether the ring lets the light through to a camera that way (unit, body frame)
	bool Clear(const V3 &d) const
	{
		if (!inner)
			return true;
		const double x = pos.x - ring.x, y = pos.y - ring.y, h = pos.z - ring.z, w = wall0 + wall1 * h;
		const double A = d.x * d.x + d.y * d.y - wall1 * wall1 * d.z * d.z;
		const double B = 2 * (x * d.x + y * d.y - w * wall1 * d.z), C = x * x + y * y - w * w, D = B * B - 4 * A * C;
		if (fabs(A) < 1e-12 || D < 0)
			return true;
		const double q = sqrt(D), s1 = (-B - q) / (2 * A), s2 = (-B + q) / (2 * A), lo = std::min(s1, s2), hi = std::max(s1, s2);
		const double s = lo > 0.004 ? lo : hi; // the LED is on the wall itself: the next crossing
		const double at = h + s * d.z;
		return s <= 0.004 || at <= hMin || at >= hMax;
	}
};

//! The configuration's LEDs are in the controller's WMR axes (x right, y down, z forward): OpenXR's are y and z negated.
inline Led LedFromWmr(const double pos[3], const double normal[3])
{
	Led l;
	l.pos = V3(pos[0], -pos[1], -pos[2]);
	l.normal = V3(normal[0], -normal[1], -normal[2]).Unit();
	return l;
}

//! Which LEDs are on the ring's inner face, and where its wall is, from the LEDs themselves (ring: its centre)
inline void SetRing(std::vector<Led> &leds, const V3 &ring)
{
	double n = 0, sh = 0, sr = 0, shh = 0, shr = 0;
	for (Led &l : leds) {
		l.ring = ring, l.inner = (l.pos - ring).Dot(l.normal) < 0;
		if (l.inner) {
			const double h = l.pos.z - ring.z, r = hypot(l.pos.x - ring.x, l.pos.y - ring.y);
			n++, sh += h, sr += r, shh += h * h, shr += h * r;
		}
	}
	const double det = n * shh - sh * sh, b = det > 1e-12 ? (n * shr - sh * sr) / det : 0, a0 = n ? (sr - b * sh) / n : 0;
	for (Led &l : leds)
		l.wall0 = a0, l.wall1 = b;
}

//! One camera's view of a frame: its centre and the blobs' rays, in the world (head pose at the capture applied).
struct View
{
	V3 centre;
	M3 worldFromCam;
	const Camera *cam = nullptr; //!< for which LEDs fall inside the image (all count when null)
	double f = 191; //!< pixels per radian near the centre: residuals in pixels
	std::vector<V3> rays;
	std::vector<int> amplitude; //!< per blob: its peak above its surroundings
	std::vector<int> owner; //!< per blob: -1, or the controller that took it
	//! per blob, when not empty: 1 for something else's (a Touch controller's LED: wmr_touchleds.h), never taken
	std::vector<uint8_t> foreign;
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
	double facing = 0.26;      //!< a LED can be seen when cos(its normal, the direction to the camera) is above this: 75 degrees
	double matchPx = 2.0;      //!< a blob this close to a LED's place explains it
	double searchPx = 3.0;     //!< the same for a candidate, not refined yet
	double pairMaxM = 0.06;    //!< LED pairs further apart than this are not tried by a search
	double minDepth = 0.08, maxDepth = 1.25; //!< Microsoft's limit
	int candidates = 8;        //!< the best candidates refined
	int maxTries = 2000;       //!< candidates a search may try
	int maxShifts = 150;       //!< and a track
	double blobPx = 0.5;       //!< a blob's place is this good (one standard deviation)
	double nearM = 0;          //!< m: closer than this the limits in pixels grow as the LEDs do (Near)
	double maxTilt = 0.14;     //!< a pose whose tilt is further from the IMU's is refused
};

//! How much wider the limits in pixels are for a LED this far away. Its place on the controller is known to about a millimetre and
//! its spot is as big as the LED: both are more pixels up close.
inline double Near(double nearM, double dist) { return dist < nearM ? nearM / std::max(dist, 0.05) : 1; }

//! How sure the orientation given to a search or a track is: the inverse of its variance about each world axis (1/rad^2)
struct OriInfo
{
	double tilt = 0, yaw = 0;
};

struct Result
{
	bool ok = false; //!< a pose was found and refined (how good it is: the caller's to judge)
	Pose pose;
	int inliers = 0;
	double rmsPx = 0;
	double score = -1e9;   //!< how much likelier the blobs are with the controller there than without (Score)
	double tiltErr = 0;    //!< radians from the IMU's tilt
	double cov[6][6] = {}; //!< of the pose: rotation (world axes, radians), position (m)
	std::vector<Match> matches;
};

//! the angle between the up directions two orientations give the body
inline double TiltBetween(const M3 &a, const M3 &b)
{
	const V3 u = a.T() * V3(0, 1, 0), w = b.T() * V3(0, 1, 0);
	return atan2(u.Cross(w).Norm(), u.Dot(w));
}

//! the LED's place and direction from a camera; its cosine to the camera, -1 when it can't be seen from there
inline double Seen(const Pose &P, const Led &l, const V3 &centre, V3 &x, V3 &dir)
{
	x = P.p + P.R * l.pos;
	const V3 to = centre - x;
	const double d = to.Norm();
	if (d < 1e-6)
		return -1;
	dir = to * (-1 / d); // camera -> LED
	const double c = -(P.R * l.normal).Dot(dir);
	return c > 0 && l.Clear(P.R.T() * (dir * -1.0)) ? c : -1;
}

//! angle (radians) between two unit rays
inline double RayAngle(const V3 &a, const V3 &b) { return atan2(a.Cross(b).Norm(), a.Dot(b)); }

//! Matches each LED a camera can see to the nearest free blob within radiusPx (each blob once: nearest pairs first).
inline void MatchLeds(const Pose &P, const std::vector<Led> &leds, const std::vector<View> &views, double radiusPx,
                      double facing, double nearM, std::vector<Match> &out)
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
		// both rays are unit: within radiusPx means a cosine above this one, so a dot product turns most pairs away
		// before the angle's atan2 (2026-12-20: 12 % of the optical thread on the headset, in this loop)
		const double radius = radiusPx * Near(nearM, (P.p - vw.centre).Norm());
		const double lim = radius / vw.f, cosLim = lim < M_PI ? cos(lim) - 1e-9 : -2;
		for (size_t i = 0; i < leds.size(); i++) {
			V3 x, dir;
			if (Seen(P, leds[i], vw.centre, x, dir) < facing)
				continue;
			for (size_t b = 0; b < vw.rays.size(); b++) {
				if (vw.owner[b] >= 0 || dir.Dot(vw.rays[b]) < cosLim)
					continue;
				const double px = RayAngle(dir, vw.rays[b]) * vw.f;
				if (px < radius)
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

//! Cholesky factor of a symmetric 6 x 6; false if not positive
inline bool Cholesky(const double A[6][6], double L[6][6])
{
	for (int i = 0; i < 6; i++)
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
	return true;
}
inline void CholeskySolve(const double L[6][6], const double b[6], double x[6])
{
	double y[6];
	for (int i = 0; i < 6; i++) {
		double s = b[i];
		for (int k = 0; k < i; k++)
			s -= L[i][k] * y[k];
		y[i] = s / L[i][i];
	}
	for (int i = 5; i >= 0; i--) {
		double s = y[i];
		for (int k = i + 1; k < 6; k++)
			s -= L[k][i] * x[k];
		x[i] = s / L[i][i];
	}
}

/*
 * The most likely pose given the matched blobs (each good to blobPx) and the orientation known beforehand (prior, as sure
 * as info says): Gauss-Newton. r.pose is refined in place; r.rmsPx (as if at arm's length: Near) and r.cov are set.
 */
inline void Refine(Result &r, const std::vector<Led> &leds, const std::vector<View> &views, const M3 &prior, const OriInfo &info,
                   const Params &prm, int iterations = 6)
{
	Pose &P = r.pose;
	double L[6][6] = {};
	for (int it = 0; it <= iterations; it++) {
		double A[6][6] = {}, g[6] = {};
		for (const Match &mm : r.matches) {
			const View &vw = views[mm.view];
			const V3 rl = P.R * leds[mm.led].pos, to = P.p + rl - vw.centre;
			const double dist = to.Norm();
			const V3 d = to * (1 / dist), b = vw.rays[mm.blob];
			const double sigma = prm.blobPx * Near(prm.nearM, dist), w2 = 1 / (sigma * sigma);
			// residual: the LED's ray minus the blob's, in the blob ray's tangent plane (two axes), in pixels
			const V3 e1 = b.Cross(fabs(b.y) < 0.9 ? V3(0, 1, 0) : V3(1, 0, 0)).Unit(), e2 = b.Cross(e1);
			for (const V3 &e : {e1, e2}) {
				const double res = vw.f * e.Dot(d);
				// d(d)/dX = (I - d d^T) / dist; dX/dp = I; dX/dw = -[rl]x (left perturbation R <- Exp(w) R)
				const V3 gx = (e - d * e.Dot(d)) * (vw.f / dist), gw = rl.Cross(gx);
				const double J[6] = {gw.x, gw.y, gw.z, gx.x, gx.y, gx.z};
				for (int i = 0; i < 6; i++) {
					g[i] += w2 * J[i] * res;
					for (int j = 0; j < 6; j++)
						A[i][j] += w2 * J[i] * J[j];
				}
			}
		}
		const V3 e = Log(P.R * prior.T());
		const double pe[3] = {e.x, e.y, e.z}, pi[3] = {info.tilt, info.yaw, info.tilt};
		for (int i = 0; i < 3; i++)
			A[i][i] += pi[i], g[i] += pi[i] * pe[i];
		for (int i = 0; i < 6; i++)
			A[i][i] += 1e-3;
		memset(L, 0, sizeof(L));
		if (!Cholesky(A, L))
			return;
		if (it == iterations)
			break;
		double neg[6], x[6];
		for (int i = 0; i < 6; i++)
			neg[i] = -g[i];
		CholeskySolve(L, neg, x);
		P.R = Exp(V3(x[0], x[1], x[2])) * P.R;
		P.p = P.p + V3(x[3], x[4], x[5]);
		if (fabs(x[0]) + fabs(x[1]) + fabs(x[2]) < 1e-5 && fabs(x[3]) + fabs(x[4]) + fabs(x[5]) < 1e-5)
			iterations = it + 1; // once more for the covariance there
	}
	for (int i = 0; i < 6; i++) {
		double u[6] = {}, x[6];
		u[i] = 1;
		CholeskySolve(L, u, x);
		for (int j = 0; j < 6; j++)
			r.cov[j][i] = x[j];
	}
	double sq = 0;
	for (const Match &mm : r.matches) {
		const View &vw = views[mm.view];
		const V3 to = P.p + P.R * leds[mm.led].pos - vw.centre;
		const double a = RayAngle(to.Unit(), vw.rays[mm.blob]) * vw.f / Near(prm.nearM, to.Norm());
		sq += a * a;
	}
	r.rmsPx = r.matches.empty() ? 0 : sqrt(sq / r.matches.size());
}

//! How likely a LED shows in a camera, from the angle between its normal and the direction to the camera (its cosine).
//! Measured 2026-12-19 on five recordings (370,000 LEDs): 95 % within 10 degrees of the normal, 81 % at 20-30, 50 % at
//! 40-50, 38 % at 60-70, 24 % at 70-80, 2 % past 80 (the ring's own shadow, Led::Clear, was still in those).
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

//! How much likelier (natural log) the blobs are with the controller at this pose than as stray lights: each LED that
//! should show counts for its blob (how close, against how crowded that image is), or against when it has none.
inline double Score(const Result &r, const std::vector<Led> &leds, const std::vector<View> &views, double nearM)
{
	double s = 0;
	std::vector<int> blobOf(leds.size() * views.size(), -1);
	for (const Match &m : r.matches)
		blobOf[m.view * leds.size() + m.led] = m.blob;
	for (size_t v = 0; v < views.size(); v++) {
		const View &vw = views[v];
		int free = 0;
		for (int o : vw.owner)
			free += o < 0;
		const double stray = (free + 2) * 10.0 / (640 * 480); // per px^2; ten times the mean: lights come in groups
		for (size_t i = 0; i < leds.size(); i++) {
			const int b = blobOf[v * leds.size() + i];
			V3 x, dir;
			const double c = Seen(r.pose, leds[i], vw.centre, x, dir);
			double px, py;
			if (b < 0 && (c < 0 || (vw.cam && !vw.cam->Project(vw.worldFromCam.T() * dir, px, py))))
				continue;
			const double p = c < 0 ? 0.02 : std::max(0.02, 0.75 * LedVisibility(c)); // 0.75: the hand, a dim LED
			if (b >= 0) {
				const double a = RayAngle(dir, vw.rays[b]) * vw.f, sigma = 0.6 * Near(nearM, (x - vw.centre).Norm()); // px
				s += log(p / (2 * M_PI * sigma * sigma) / stray) - a * a / (2 * sigma * sigma);
			} else {
				s += log(1 - p);
			}
		}
	}
	return s;
}

//! Match, refine, match again with the refined pose, refine: the pose and how well it explains the blobs.
inline Result Fit(const Pose &start, const std::vector<Led> &leds, const std::vector<View> &views, const M3 &prior,
                  const OriInfo &info, const Params &prm)
{
	Result r;
	r.pose = start;
	for (double radius : {prm.searchPx, prm.matchPx, prm.matchPx}) {
		MatchLeds(r.pose, leds, views, radius, prm.facing, prm.nearM, r.matches);
		if (r.matches.size() < 3)
			return r;
		Refine(r, leds, views, prior, info, prm);
	}
	r.inliers = (int)r.matches.size();
	r.tiltErr = TiltBetween(r.pose.R, prior);
	r.ok = r.tiltErr <= prm.maxTilt;
	// and how far the orientation is from the one known beforehand
	const V3 e = Log(r.pose.R * prior.T());
	r.score = Score(r, leds, views, prm.nearM) - ((e.x * e.x + e.z * e.z) * info.tilt + e.y * e.y * info.yaw) / 2;
	return r;
}

//! How many LEDs a candidate pose explains (within px) in one view (only), or in all but one (skip)
inline int CountExplained(const Pose &P, const std::vector<Led> &leds, const std::vector<View> &views, double px, double facing,
                          double nearM, const View *only = nullptr, const View *skip = nullptr)
{
	int n = 0;
	for (const View &vw : views) {
		if (vw.rays.empty() || (only && &vw != only) || &vw == skip)
			continue;
		const double lim = px * Near(nearM, (P.p - vw.centre).Norm()) / vw.f, cosLim = 1 - lim * lim / 2;
		for (const Led &l : leds) {
			V3 x, dir;
			if (Seen(P, l, vw.centre, x, dir) < facing)
				continue;
			for (size_t b = 0; b < vw.rays.size(); b++)
				if (dir.Dot(vw.rays[b]) > cosLim && vw.owner[b] < 0) {
					n++;
					break;
				}
		}
	}
	return n;
}

//! The best few candidate poses, most LEDs explained first, one per place
class Candidates
{
public:
	struct Cand
	{
		int count;
		Pose pose;
	};
	explicit Candidates(int max) : max(max) {}
	bool Wants(int count) const { return (int)top.size() < max || count > top.back().count; }
	void Add(int count, const Pose &P)
	{
		for (Cand &t : top)
			if ((t.pose.p - P.p).Norm() < 0.01 && AngleBetween(t.pose.R, P.R) < 0.05) {
				if (count > t.count)
					t = Cand{count, P}, Sort();
				return;
			}
		if ((int)top.size() == max)
			top.pop_back();
		top.push_back(Cand{count, P});
		Sort();
	}
	std::vector<Cand> top;

private:
	void Sort() { std::stable_sort(top.begin(), top.end(), [](const Cand &a, const Cand &b) { return a.count > b.count; }); }
	int max;
};

/*
 * The pose from nothing but the IMU's tilt: two blobs of one camera, two LEDs, the heading and the depths in closed form;
 * the candidates explaining most LEDs are refined, the likeliest returned. imu: the IMU's orientation (heading arbitrary).
 * Its tilt is good to tiltSigma (radians). With a heading known to within yawTol (radians), only those are tried: fewer candidates, fewer false poses.
 * At most prm.maxTries candidates (a room full of lamps: 230 ms on the headset without it); turn moves where it starts.
 */
inline Result Search(const M3 &imu, double tiltSigma, const std::vector<Led> &leds, const std::vector<View> &views, const Params &prm,
                     const double *yawHint = nullptr, double yawTol = M_PI, unsigned turn = 0)
{
	struct Pair
	{
		int i, j;
		V3 off; //!< from one to the other, in the IMU's frame
		V3 hinted; //!< the same turned to the heading hinted at
		double len;
	};
	const double ch = yawHint ? cos(*yawHint) : 1, sh = yawHint ? sin(*yawHint) : 0;
	const double slack = yawHint && yawTol < 1.5 ? sin(yawTol) : 2;
	std::vector<Pair> pairs; // close together and able to face one camera at once
	for (size_t i = 0; i < leds.size(); i++)
		for (size_t j = 0; j < leds.size(); j++)
			if (i != j && (leds[i].pos - leds[j].pos).Norm() < prm.pairMaxM && leds[i].normal.Dot(leds[j].normal) > 0.2)
			{
				const V3 o = imu * (leds[j].pos - leds[i].pos);
				pairs.push_back({(int)i, (int)j, o, V3(ch * o.x + sh * o.z, o.y, ch * o.z - sh * o.x), o.Norm()});
			}
	Candidates best(prm.candidates);
	int tries = 0, work = 0;
	for (size_t vi = 0; vi < views.size(); vi++) {
		const View &vw = views[(vi + turn) % views.size()];
		const size_t nb = vw.rays.size();
		for (size_t ai = 0; ai < nb; ai++) {
			const size_t a = (ai + (size_t)turn * 7) % nb;
			if (tries >= prm.maxTries * (int)(vi + 1) / (int)views.size())
				break; // the rest of the time is the other cameras'
			if (vw.owner[a] >= 0)
				continue;
			for (size_t b = 0; b < nb; b++) {
				// each pair of blobs once: a pair of LEDs comes in both orders
				if (b == a || ((a < b) != ((a + b) % 2 == 0)) || vw.owner[b] >= 0)
					continue;
				const V3 &ra = vw.rays[a], &rb = vw.rays[b];
				const double rab = ra.Dot(rb), sep = RayAngle(ra, rb);
				if (sep > prm.pairMaxM / prm.minDepth || sep < 0.002 / prm.maxDepth)
					continue;
				const V3 n = ra.Cross(rb).Unit();
				const double det = 1 - rab * rab;
				if (det < 1e-12)
					continue;
				if ((work += (int)pairs.size()) > 20) // the loop below costs too: about a twentieth of a candidate a pair
					tries += work / 20, work %= 20;
				for (const Pair &pr : pairs) {
					// too far apart for these two LEDs, or not at any heading near the one hinted at (no trigonometry yet)
					if (sep * prm.minDepth > pr.len || fabs(n.Dot(pr.hinted)) > slack * pr.len)
						continue;
					// the offset between the LEDs, D = Ry(yaw) off, lies in the rays' plane: n . D = 0
					const double A = n.x * pr.off.x + n.z * pr.off.z, B = n.x * pr.off.z - n.z * pr.off.x, C = n.y * pr.off.y;
					const double rr = sqrt(A * A + B * B);
					if (rr < 1e-9 || fabs(C) > rr)
						continue;
					const double phi = atan2(B, A), dlt = acos(-C / rr);
					for (const double yaw : {phi + dlt, phi - dlt}) {
						if (yawHint && fabs(remainder(yaw - *yawHint, 2 * M_PI)) > yawTol)
							continue;
						const double c = cos(yaw), s = sin(yaw);
						const V3 D(c * pr.off.x + s * pr.off.z, pr.off.y, c * pr.off.z - s * pr.off.x);
						// sb rb - sa ra = D, in the plane
						const double da = D.Dot(ra), db = D.Dot(rb), sa = (db * rab - da) / det, sb = (db - da * rab) / det;
						if (sa < prm.minDepth || sb < prm.minDepth || sa > prm.maxDepth || sb > prm.maxDepth)
							continue;
						Pose P;
						P.R = RotY(yaw) * imu;
						P.p = vw.centre + ra * sa - P.R * leds[pr.i].pos;
						V3 x, dir;
						if (Seen(P, leds[pr.i], vw.centre, x, dir) < prm.facing || Seen(P, leds[pr.j], vw.centre, x, dir) < prm.facing)
							continue;
						tries++;
						int count = CountExplained(P, leds, views, prm.searchPx, prm.facing, prm.nearM, &vw);
						if (count < 3)
							continue;
						count += CountExplained(P, leds, views, prm.searchPx, prm.facing, prm.nearM, nullptr, &vw);
						if (count >= 4 && best.Wants(count))
							best.Add(count, P);
					}
				}
			}
		}
	}
	Result r;
	const OriInfo info{1 / (tiltSigma * tiltSigma), 0};
	for (const Candidates::Cand &c : best.top) {
		const Result t = Fit(c.pose, leds, views, RotY(YawBetween(c.pose.R, imu)) * imu, info, prm);
		if (!t.ok || (yawHint && fabs(remainder(YawBetween(t.pose.R, imu) - *yawHint, 2 * M_PI)) > yawTol + 0.05))
			continue;
		if (!r.ok || t.score > r.score)
			r = t;
	}
	return r;
}

/*
 * From a predicted pose: the orientation is good, the position may be a LED's spacing off, where matching each LED to its
 * nearest blob locks one LED too far. So the shifts that put a predicted LED on a blob within radiusPx of it are scored by
 * the LEDs they explain, the best refined, the likeliest returned.
 */
inline Result Track(const Pose &predicted, const std::vector<Led> &leds, const std::vector<View> &views, const OriInfo &info,
                    double radiusPx, const Params &prm)
{
	Candidates best(prm.candidates);
	best.Add(CountExplained(predicted, leds, views, prm.searchPx, prm.facing, prm.nearM), predicted);
	std::vector<V3> tried{predicted.p};
	for (const View &vw : views) {
		const double lim2 = radiusPx * radiusPx / (vw.f * vw.f), cosLim = 1 - lim2 / 2;
		for (const Led &l : leds) {
			V3 x, dir;
			if (Seen(predicted, l, vw.centre, x, dir) < prm.facing)
				continue;
			const double dist = (x - vw.centre).Norm();
			for (size_t b = 0; b < vw.rays.size(); b++) {
				if (vw.owner[b] >= 0 || dir.Dot(vw.rays[b]) < cosLim)
					continue;
				Pose P = predicted;
				P.p = P.p + (vw.rays[b] - dir) * dist; // the LED onto the blob's ray, same distance
				bool dup = false; // the same shift comes from every LED that moved with it
				for (size_t i = 0; i < tried.size() && !dup; i++)
					dup = (tried[i] - P.p).Norm() < 0.002;
				if (dup)
					continue;
				if ((int)tried.size() >= prm.maxShifts)
					continue;
				tried.push_back(P.p);
				const int n = CountExplained(P, leds, views, prm.searchPx, prm.facing, prm.nearM);
				if (best.Wants(n))
					best.Add(n, P);
			}
		}
	}
	Result r;
	for (const Candidates::Cand &c : best.top) {
		const Result t = Fit(c.pose, leds, views, predicted.R, info, prm);
		if (t.ok && (!r.ok || t.score > r.score))
			r = t;
	}
	return r;
}

} // namespace q1opt
