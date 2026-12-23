// A rendered room for the passthrough's offline tools (dense_eval, passthrough_sim): planes, boxes and balls with noise
// textures, a hand with its arm, and the headset's cameras looking at it through the factory calibration's model. No camera
// picture is ever involved.
#pragma once

#include <math.h>
#include <stdint.h>

#include <algorithm>
#include <vector>

#include "camcalib.h"

struct V3
{
	double x = 0, y = 0, z = 0;
};
static V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static V3 operator*(V3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
static double Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// ---- camera helpers -------------------------------------------------------------------------------------------------

// raw pixel -> raw camera direction (inverse of CamModel::Project)
static V3 Unproject(const CamModel &c, double px, double py)
{
	double ut = (px - c.cx) / c.f, vt = (py - c.cy) / c.f, u = ut, v = vt;
	for (int it = 0; it < 12; it++) {
		double r2 = u * u + v * v;
		u = ut - (2 * c.p[0] * u * v + c.p[1] * (r2 + 2 * u * u));
		v = vt - (c.p[1] * 2 * u * v + c.p[0] * (r2 + 2 * v * v));
		// (the second line uses the freshly updated u: fine for these tiny tangential terms)
	}
	double thd = sqrt(u * u + v * v), th = thd;
	for (int it = 0; it < 20; it++) {
		double t2 = th * th, poly = 1, dpoly = 1, tp = 1;
		for (int i = 0; i < 6; i++) {
			tp *= t2;
			poly += c.k[i] * tp;
			dpoly += c.k[i] * (2 * i + 3) * tp;
		}
		th -= (th * poly - thd) / dpoly;
	}
	double s = sin(th), co = cos(th);
	return thd > 1e-12 ? V3{s * u / thd, s * v / thd, co} : V3{0, 0, 1};
}

static V3 DevDir(const CamModel &c, V3 d) // raw camera direction -> device frame
{
	return {c.R[0][0] * d.x + c.R[0][1] * d.y + c.R[0][2] * d.z, c.R[1][0] * d.x + c.R[1][1] * d.y + c.R[1][2] * d.z,
	        c.R[2][0] * d.x + c.R[2][1] * d.y + c.R[2][2] * d.z};
}

//! Four cameras placed as the Quest 1's, near enough, for a PC without a headset's calibration: the lens is camcalib.h's typical one,
//! and the directions were fitted (2026-12-23) to what docs/passthrough.md says of the coverage: a bottom camera ends 21 degrees
//! past straight ahead towards the other eye at eye level, 64 at 30 degrees down, and 36 to 40 degrees up; a side's two together end at
//! 46 at eye level. No headset's own numbers.
static void NominalCalibration(std::vector<CamModel> &cams)
{
	for (CamModel &c : cams) {
		const bool right = c.id >= 2, top = c.id & 1;
		const double s = right ? -1 : 1, deg = M_PI / 180, yaw = s * 30 * deg, pitch = (top ? 5 : -35) * deg, roll = s * (top ? 15 : 75) * deg;
		const double cy = cos(yaw), sy = sin(yaw), cp = cos(pitch), sp = sin(pitch), cr = cos(roll), sr = sin(roll);
		// the raw camera's axes (x right, y down, z ahead), rolled, then pitched up and turned out, in the device frame
		const double axis[3][3] = {{cr, -sr, 0}, {-sr, -cr, 0}, {0, 0, -1}};
		for (int k = 0; k < 3; k++) {
			const double x = axis[k][0], y = axis[k][1] * cp - axis[k][2] * sp, z = axis[k][1] * sp + axis[k][2] * cp;
			c.R[0][k] = cy * x + sy * z, c.R[1][k] = y, c.R[2][k] = -sy * x + cy * z;
		}
		c.t[0] = -s * (top ? 0.065 : 0.055), c.t[1] = top ? 0.03 : -0.03, c.t[2] = -0.06;
		c.calibrated = true, c.rot = UprightRotation(c);
	}
}

// ---- synthetic world -----------------------------------------------------------------------------------------------

struct Pose // device -> world
{
	double R[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
	V3 t;
	V3 Rot(V3 v) const { return {R[0] * v.x + R[1] * v.y + R[2] * v.z, R[3] * v.x + R[4] * v.y + R[5] * v.z, R[6] * v.x + R[7] * v.y + R[8] * v.z}; }
	V3 Apply(V3 p) const { return Rot(p) + t; }
	void M34(double m[12]) const
	{
		for (int r = 0; r < 3; r++) {
			for (int c = 0; c < 3; c++)
				m[r * 4 + c] = R[r * 3 + c];
			m[r * 4 + 3] = r == 0 ? t.x : r == 1 ? t.y : t.z;
		}
	}
};

static Pose YawPose(double yawDeg, V3 t)
{
	Pose p;
	double a = yawDeg * M_PI / 180, c = cos(a), s = sin(a);
	p.R[0] = c, p.R[2] = s, p.R[6] = -s, p.R[8] = c;
	p.t = t;
	return p;
}

static uint32_t Hash3(int x, int y, int z, int seed)
{
	uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + (uint32_t)z * 2147483647u + (uint32_t)seed * 1274126177u;
	h = (h ^ (h >> 13)) * 1274126177u;
	return h ^ (h >> 16);
}
static double VNoise(V3 p, int seed) // value noise in [0,1]
{
	int ix = (int)floor(p.x), iy = (int)floor(p.y), iz = (int)floor(p.z);
	double fx = p.x - ix, fy = p.y - iy, fz = p.z - iz;
	fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy), fz = fz * fz * (3 - 2 * fz);
	double v = 0;
	for (int k = 0; k < 8; k++) {
		int dx = k & 1, dy = (k >> 1) & 1, dz = (k >> 2) & 1;
		double w = (dx ? fx : 1 - fx) * (dy ? fy : 1 - fy) * (dz ? fz : 1 - fz);
		v += w * (Hash3(ix + dx, iy + dy, iz + dz, seed) & 0xFFFF) / 65535.0;
	}
	return v;
}
static double Tex(V3 p, double s0, double contrast, int seed)
{
	double v = 0.5 * VNoise(p * s0, seed) + 0.3 * VNoise(p * (s0 * 3.1), seed + 1) + 0.2 * VNoise(p * (s0 * 9.7), seed + 2);
	return 0.5 + (v - 0.5) * contrast;
}

struct Hit
{
	double t = 1e30;
	int obj = -1;
	V3 p;
};

struct Scene
{
	double contrast = 1;
	bool desk = false; //!< the headset lies on a desk: too near for any pair to match
	bool office = false; //!< sitting at a white desk, blown out in the cameras: its edges against the wall and the floor
	bool light = false; //!< and the arm in it has a light sleeve with folds, nearly blown out, a watch, and curtains behind it
	bool hand = false; //!< a hand (a ball of 9 cm) at handPos with the arm behind it (dense_eval's RunLive)
	V3 handPos;
	struct Capsule
	{
		V3 a, b;
		double r;
	};
	std::vector<Capsule> arm; //!< a hand with fingers and its forearm (OpenHand), relative to handPos; empty = none

	//! An open right hand, its palm's centre at handPos, seen from its back, the fingers up, the forearm down towards the body
	void OpenHand()
	{
		arm = {{{-0.028, -0.035, 0}, {-0.025, 0.035, 0}, 0.018}, {{0, -0.04, 0}, {0, 0.04, 0}, 0.018}, {{0.028, -0.035, 0}, {0.025, 0.035, 0}, 0.018},
		       {{0.03, 0.04, 0}, {0.045, 0.10, -0.01}, 0.008},   {{0.01, 0.045, 0}, {0.015, 0.125, -0.01}, 0.009},
		       {{-0.01, 0.045, 0}, {-0.015, 0.125, -0.01}, 0.009}, {{-0.028, 0.04, 0}, {-0.04, 0.11, -0.01}, 0.009},
		       {{-0.035, -0.02, 0}, {-0.085, 0.04, -0.005}, 0.011}, {{0, -0.05, 0.01}, {0.04, -0.30, 0.17}, 0.034}};
	}
	//! The same hand at the end of an arm stretched out over the desk, in a wide sleeve
	void StretchedArm()
	{
		OpenHand();
		for (Capsule &c : arm) // the fingers forward and up
			c.a = Tilt(c.a), c.b = Tilt(c.b);
		arm.back() = {{0, -0.03, 0.05}, {-0.10, -0.17, 0.36}, 0.045};
	}
	static V3 Tilt(V3 p) { return {p.x, p.y * 0.77 + p.z * 0.64, p.z * 0.77 - p.y * 0.64}; }
	// returns the nearest hit of the ray o + t d (d unit), t > 1e-3
	Hit Cast(V3 o, V3 d) const
	{
		Hit h;
		auto plane = [&](int id, V3 n, double off) { // n . p = off
			double dn = Dot(n, d);
			if (fabs(dn) < 1e-9)
				return;
			double t = (off - Dot(n, o)) / dn;
			if (t > 1e-3 && t < h.t)
				h.t = t, h.obj = id, h.p = o + d * t;
		};
		auto box = [&](int id, V3 lo, V3 hi) {
			double t0 = 1e-3, t1 = h.t;
			const double od[3] = {o.x, o.y, o.z}, dd[3] = {d.x, d.y, d.z}, l[3] = {lo.x, lo.y, lo.z}, u[3] = {hi.x, hi.y, hi.z};
			for (int a = 0; a < 3; a++) {
				if (fabs(dd[a]) < 1e-12) {
					if (od[a] < l[a] || od[a] > u[a])
						return;
					continue;
				}
				double ta = (l[a] - od[a]) / dd[a], tb = (u[a] - od[a]) / dd[a];
				if (ta > tb)
					std::swap(ta, tb);
				t0 = std::max(t0, ta), t1 = std::min(t1, tb);
				if (t0 > t1)
					return;
			}
			if (t0 < h.t)
				h.t = t0, h.obj = id, h.p = o + d * t0;
		};
		auto sphere = [&](int id, V3 c, double r) {
			V3 oc = o - c;
			double b = Dot(oc, d), cc = Dot(oc, oc) - r * r, disc = b * b - cc;
			if (disc < 0)
				return;
			double t = -b - sqrt(disc);
			if (t > 1e-3 && t < h.t)
				h.t = t, h.obj = id, h.p = o + d * t;
		};
		// world: x right, y up, -z forward; the head starts at the origin, 1.5 m above the floor
		plane(0, {0, 1, 0}, -1.5);               // floor
		plane(1, {0, 0, 1}, -3.5);               // far wall
		plane(2, {1, 0, 0}, -2.2);               // left wall
		plane(3, {1, 0, 0}, 2.6);                // right wall
		plane(4, {0, 0, 1}, 2.5);                // wall behind
		plane(5, {0, 1, 0}, 1.4);                // ceiling
		if (!office) {
			box(6, {-0.5, -0.80, -1.3}, {0.5, -0.74, -0.5});     // table top
			box(7, {-0.45, -1.5, -1.25}, {-0.39, -0.80, -1.19}); // table leg
			sphere(9, {0.65, -0.45, -1.5}, 0.3);                 // ball
		}
		box(8, {-1.9, -1.5, -3.2}, {-1.3, 0.1, -2.5});     // cabinet
		box(10, {1.2, -1.5, -2.2}, {1.7, -0.6, -1.7});     // box on the floor
		if (office) {
			box(12, {-0.25, -0.45, -0.80}, {1.3, -0.41, -0.15});  // the top
			box(13, {-0.23, -1.5, -0.78}, {-0.20, -0.45, -0.20}); // its side
			plane(1, {0, 0, 1}, -1.75);
			box(14, {0.25, -0.41, -0.72}, {0.42, -0.30, -0.70});  // a screen, and a black box, standing on it
			box(15, {0.50, -0.41, -0.65}, {0.58, -0.30, -0.57});
			box(15, {0.05, -0.41, -0.48}, {0.12, -0.38, -0.38});  // and a flat one
		}
		if (desk)
			box(6, {-0.8, -0.2, -0.7}, {0.8, -0.09, 0.4});
		if (hand) {
			sphere(11, handPos, 0.09);
			for (int i = 1; i <= 6; i++) // the arm: smaller balls back and down towards the body
				sphere(11, handPos + V3{0.02 * i, -0.05 * i, 0.045 * i}, 0.06);
		}
		if (!arm.empty()) {
			// the ball around it all first (the arm is ~25 cm around (0.02, -0.1, 0.08))
			const V3 oc = o - (handPos + V3{0.0, -0.1, 0.07});
			const double b = Dot(oc, d), far = light ? 0.45 : 0.29;
			if (b * b - Dot(oc, oc) + far * far > 0)
				for (const Capsule &c : arm) {
					const double t = CastCapsule(o - handPos, d, c);
					if (t > 1e-3 && t < h.t)
						h.t = t, h.obj = 11, h.p = o + d * t;
				}
		}
		return h;
	}
	static double CastCapsule(V3 o, V3 d, const Capsule &c)
	{
		const V3 ba = c.b - c.a, oa = o - c.a;
		const double baba = Dot(ba, ba), bard = Dot(ba, d), baoa = Dot(ba, oa), rdoa = Dot(d, oa), oaoa = Dot(oa, oa);
		const double A = baba - bard * bard, C = baba * oaoa - baoa * baoa - c.r * c.r * baba;
		double B = baba * rdoa - baoa * bard;
		double h = B * B - A * C;
		if (h < 0)
			return -1;
		const double t = (-B - sqrt(h)) / std::max(1e-12, A), y = baoa + t * bard;
		if (y > 0 && y < baba)
			return t;
		const V3 oc = y <= 0 ? oa : o - c.b;
		B = Dot(d, oc), h = B * B - (Dot(oc, oc) - c.r * c.r);
		return h > 0 ? -B - sqrt(h) : -1;
	}
	double Shade(const Hit &h) const
	{
		V3 p = h.p;
		const double contrast = office && h.obj <= 5 ? this->contrast * 0.3 : this->contrast; // bare walls and floor
		double v;
		switch (h.obj) {
		case 0: v = Tex({p.x, 0, p.z}, 25, contrast, 1) * 0.55 + 0.15; break; // carpet
		case 1: v = Tex({p.x, p.y, 0}, 6, contrast * 0.5, 2) * 0.5 + 0.35; break; // painted wall
		case 2:
		case 3:
		case 4: v = Tex({p.z, p.y, p.x}, 5, contrast * 0.5, 3) * 0.5 + 0.3; break;
		case 5: v = 0.8 - 0.1 * Tex({p.x, 0, p.z}, 4, contrast, 4); break;
		case 6: v = Tex({p.x, 0, p.z}, 40, contrast, 5) * 0.6 + 0.25; break;
		case 7: v = 0.2 + 0.1 * Tex(p, 30, contrast, 6); break;
		case 8: v = Tex(p, 18, contrast, 7) * 0.5 + 0.2; break;
		case 9: v = Tex(p, 35, contrast, 8) * 0.7 + 0.2; break;
		case 10: v = Tex(p, 20, contrast, 9) * 0.6 + 0.25; break;
		case 11:
			v = Tex((p - handPos), 45, contrast * 0.6, 10) * 0.4 + 0.45; // skin: weak texture, brighter than the room
			if (light) {
				const V3 q = p - handPos;
				const double along = Dot(q - V3{0, -0.03, 0.05}, V3{-0.28, -0.40, 0.87});
				if (along > 0.045) // the sleeve: no texture but its folds
					v = 0.86 + 0.06 * (Tex(q, 60, contrast, 16) - 0.5) - 0.8 * std::max(0.0, VNoise({along * 22 + q.x * 9, q.y * 14, 0}, 17) - 0.68);
				else if (along > 0.015)
					v = 0.1 + 0.1 * Tex(q, 80, contrast, 18);
				else
					v = std::min(1.0, v * 1.15);
			} else if (office && p.y < handPos.y - 0.04)
				v *= 0.3; // a dark sleeve
			else if (office)
				v *= 0.65;
			break;
		case 12: return (light ? 0.62 : 1.25) + 0.04 * (Tex({p.x, 0, p.z}, 30, contrast, 12) - 0.5);
		case 13: v = 0.75 + 0.1 * (Tex(p, 20, contrast, 13) - 0.5); break;
		case 14: v = 0.2 + 0.5 * (Tex(p, 60, 1, 14) > 0.55); break;
		case 15: v = 0.08 + 0.1 * Tex(p, 60, contrast, 15); break;
		default: v = 0.3;
		}
		if (light && h.obj == 1 && p.x > -0.2 && p.x < 0.9) // curtains: their folds
			v = 0.42 + 0.16 * sin(p.x * 38 + 1.5 * sin(p.x * 11));
		else if (light && h.obj == 1 && p.x <= -0.2) // and something dark
			v = 0.12 + 0.25 * Tex(p, 9, contrast, 19);
		// a poster on the far wall: strong texture
		if (h.obj == 1 && !office && p.x > -0.8 && p.x < 0.4 && p.y > -0.2 && p.y < 0.8)
			v = Tex(p, 50, contrast * 1.6, 11) * 0.8 + 0.1;
		return std::max(0.0, std::min(1.0, v));
	}
};

struct Rng
{
	uint64_t s = 88172645463325252ull;
	double U()
	{
		s ^= s << 13, s ^= s >> 7, s ^= s << 17;
		return (s >> 11) * (1.0 / 9007199254740992.0);
	}
	double G() { return sqrt(-2 * log(U() + 1e-12)) * cos(6.2831853 * U()); }
};

static void RenderCam(const Scene &sc, const CamModel &c, const Pose &pose, double noise, double gain, std::vector<uint8_t> &img, Rng &rng)
{
	img.assign((size_t)c.w * c.h, 0);
	std::vector<float> lin((size_t)c.w * c.h, 0);
	V3 o = pose.Apply({c.t[0], c.t[1], c.t[2]});
	for (int y = 0; y < c.h; y++)
		for (int x = 0; x < c.w; x++) {
			double px = x, py = y; // centres at integers
			V3 dr = Unproject(c, px, py);
			double th = acos(std::max(-1.0, std::min(1.0, dr.z)));
			if (th > 1.35) { // lens edge: dark
				lin[(size_t)y * c.w + x] = 0.02f;
				continue;
			}
			V3 d = pose.Rot(DevDir(c, dr));
			Hit h = sc.Cast(o, d);
			float v = h.obj < 0 ? 0.3f : (float)sc.Shade(h);
			v *= (float)(1.0 - 0.45 * pow(th / 1.35, 2)); // vignetting
			lin[(size_t)y * c.w + x] = v * 230.0f * (float)gain;
		}
	// lens softness: [1 2 1] x [1 2 1], then sensor noise
	for (int y = 0; y < c.h; y++)
		for (int x = 0; x < c.w; x++) {
			float s = 0, w = 0;
			for (int dy = -1; dy <= 1; dy++)
				for (int dx = -1; dx <= 1; dx++) {
					int xx = x + dx, yy = y + dy;
					if (xx < 0 || yy < 0 || xx >= c.w || yy >= c.h)
						continue;
					float k = (dx ? 1 : 2) * (dy ? 1 : 2);
					s += k * lin[(size_t)yy * c.w + xx], w += k;
				}
			double v = s / w + noise * rng.G();
			img[(size_t)y * c.w + x] = (uint8_t)std::max(0.0, std::min(255.0, v + 0.5));
		}
}
