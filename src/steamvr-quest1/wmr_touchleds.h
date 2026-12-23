// wmr_touchleds.h: a Touch controller's LEDs in the CONTROLLER frames, so that the WMR tracker keeps them out
// (docs/wmr-controllers.md, "The Touch controllers' LEDs kept out by their model").
//
// Meta's tracking flashes the Touch controllers' LEDs on the same exposures as the WMR ones. Until 2026-12-20 the blobs on
// rays within 15 cm of a Touch controller's grip were all kept out: a WMR controller beside it lost its own LEDs (user: the
// tracking dropped with the controllers very close, a WMR and a Touch above all). Now each LED of the Touch controller's
// model (the calibration the sensors HAL keeps for it, /data/vendor/misc/sensors/controllercal/<id>, readable by all) is
// placed where Meta's tracking has the controller at the capture, and only the blobs on those places are kept out.
//
// Pure logic: test_wmr_touchleds.cpp.
#pragma once

#include "../q1wmr/q1vtouch_model.h"
#include "wmr_optical.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace q1touch {

using q1opt::Led;
using q1opt::M3;
using q1opt::V3;

//! A Touch controller's LED model, as its calibration gives it: "ModelPoints": {"Point0": [x, y, z, nx, ny, nz, ...], ...},
//! and "ImuPosition": [x, y, z]
struct Model
{
	std::vector<V3> pos, normal;
	V3 imu;
	bool Empty() const { return pos.empty(); }
};

//! The numbers of a JSON array that starts at s (on its '['), at most n; how many were read
inline int Numbers(const char *s, double *out, int n)
{
	if (!s || *s != '[')
		return 0;
	int k = 0;
	for (const char *p = s + 1; *p && *p != ']' && k < n;) {
		char *e;
		const double v = strtod(p, &e);
		if (e == p) {
			p++;
			continue;
		}
		out[k++] = v;
		p = e;
	}
	return k;
}

//! Parses a calibration (the HAL's cache file: some bytes, then the JSON). False without at least 4 model points.
inline bool Parse(const std::string &text, Model &m)
{
	m = Model();
	const size_t mp = text.find("\"ModelPoints\"");
	if (mp == std::string::npos)
		return false;
	const size_t end = text.find('}', mp);
	for (int i = 0; i < 64; i++) {
		char key[24];
		snprintf(key, sizeof(key), "\"Point%d\"", i);
		const size_t at = text.find(key, mp);
		if (at == std::string::npos || (end != std::string::npos && at > end))
			break;
		const size_t br = text.find('[', at);
		double v[6];
		if (br == std::string::npos || Numbers(text.c_str() + br, v, 6) != 6)
			return false;
		m.pos.push_back(V3(v[0], v[1], v[2]));
		m.normal.push_back(V3(v[3], v[4], v[5]).Unit());
	}
	const size_t ip = text.find("\"ImuPosition\"");
	double v[3];
	const size_t ib = ip == std::string::npos ? ip : text.find('[', ip);
	if (ib != std::string::npos && Numbers(text.c_str() + ib, v, 3) == 3)
		m.imu = V3(v[0], v[1], v[2]);
	return m.pos.size() >= 4;
}

//! /run/q1track/controllers (device/fakelogd.py): one line a controller, "<id, hex> <subtype: 1 left, 2 right> <connected>
//! <type: 2 Quest 1, 4 Quest 2>", several a hand at times (a Quest 1 and a Quest 2 one). The id of the hand's connected
//! controller, else of its first; 0 when there is none. The real ones: the Touch controller we make up for Meta's tracking
//! (q1vtouch_model.h) is in no room, the cameras never see its LEDs.
inline uint64_t HandId(const std::string &text, int hand)
{
	const char *p = text.c_str();
	uint64_t off = 0;
	while (*p) {
		unsigned long long id = 0;
		int sub = 0, on = 0;
		const char *nl = strchr(p, '\n');
		const std::string line = nl ? std::string(p, nl) : std::string(p);
		if (sscanf(line.c_str(), "%llx %d %d", &id, &sub, &on) == 3 && sub == hand + 1 && !q1vtouch_is_id(id)) {
			if (on)
				return id;
			if (!off)
				off = id;
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	return off;
}

//! The LEDs of the Touch controller we make up for Meta's tracking, in its model's frame: the WMR controller's body
inline std::vector<Led> VtouchLeds(int hand)
{
	std::vector<Led> v;
	for (int i = 0; i < Q1VTOUCH_LEDS; i++) {
		float p[3], n[3];
		q1vtouch_led(hand, i, p, n);
		Led l;
		l.pos = V3(p[0], p[1], p[2]), l.normal = V3(n[0], n[1], n[2]).Unit();
		v.push_back(l);
	}
	return v;
}

//! Where the model's points are taken from, until one is known (it is chosen from what the cameras see: Frames):
//! the model's axes as they are or with y and z negated (as the WMR configuration's), from the pose's origin or from
//! the IMU's position in the model
enum Frame
{
	kAsIs,
	kAsIsFromImu,
	kYZ,
	kYZFromImu,
	kFrames
};

//! The model's LEDs in the frame of the pose Meta's tracking gives, as frame f has it
inline std::vector<Led> Leds(const Model &m, Frame f)
{
	std::vector<Led> out;
	const bool yz = f == kYZ || f == kYZFromImu, imu = f == kAsIsFromImu || f == kYZFromImu;
	for (size_t i = 0; i < m.pos.size(); i++) {
		V3 p = m.pos[i] - (imu ? m.imu : V3()), n = m.normal[i];
		if (yz)
			p = V3(p.x, -p.y, -p.z), n = V3(n.x, -n.y, -n.z);
		Led l;
		l.pos = p, l.normal = n;
		out.push_back(l);
	}
	return out;
}

//! A Touch controller's poses (OpenXR local space) as the controllers' update thread sees them, for the pose at a capture
class History
{
public:
	struct Sample
	{
		int64_t t = 0;
		V3 p;
		double q[4] = {1, 0, 0, 0}; //!< w, x, y, z
	};
	void Add(const Sample &s)
	{
		if (n && s.t <= ring[(n - 1) % kN].t)
			return;
		ring[n % kN] = s, n++;
	}
	//! The pose at t, between the two samples around it, or the newest when t is within 20 ms after it
	bool At(int64_t t, q1opt::Pose &out) const
	{
		if (!n)
			return false;
		const Sample &last = ring[(n - 1) % kN];
		if (t >= last.t) {
			if (t - last.t > 20000000)
				return false;
			return Set(last, last, 0, out);
		}
		for (uint32_t k = 1; k < kN && k < n; k++) {
			const Sample &a = ring[(n - 1 - k) % kN], &b = ring[(n - k) % kN];
			if (a.t <= t)
				return b.t - a.t < 100000000 && Set(a, b, (double)(t - a.t) / (double)(b.t - a.t), out);
		}
		return false;
	}

private:
	static bool Set(const Sample &a, const Sample &b, double f, q1opt::Pose &out)
	{
		double q[4], s = a.q[0] * b.q[0] + a.q[1] * b.q[1] + a.q[2] * b.q[2] + a.q[3] * b.q[3] < 0 ? -1 : 1, nn = 0;
		for (int i = 0; i < 4; i++)
			q[i] = a.q[i] + f * (s * b.q[i] - a.q[i]), nn += q[i] * q[i];
		nn = sqrt(nn);
		if (nn < 1e-9)
			return false;
		for (double &x : q)
			x /= nn;
		out.R = q1opt::FromQuat(q);
		out.p = a.p + (b.p - a.p) * f;
		return true;
	}
	static constexpr uint32_t kN = 32;
	Sample ring[kN];
	uint32_t n = 0;
};

//! Marks (View::foreign, when mark) in each view the blobs on the LEDs of a Touch controller at P, within px pixels;
//! counts the LEDs a camera could see and those with a blob there (how well the model and the pose fit the pictures)
inline void Mark(const q1opt::Pose &P, const std::vector<Led> &leds, std::vector<q1opt::View> &views, double px,
                 double facing, bool mark, int &seen, int &hit)
{
	seen = hit = 0;
	for (q1opt::View &v : views) {
		if (mark)
			v.foreign.resize(v.rays.size(), 0);
		const double cosLim = cos(px / v.f);
		for (const Led &l : leds) {
			V3 x, dir;
			if (q1opt::Seen(P, l, v.centre, x, dir) < facing)
				continue;
			double u, w;
			if (v.cam && !v.cam->Project(v.worldFromCam.T() * dir, u, w))
				continue;
			seen++;
			bool any = false;
			for (size_t b = 0; b < v.rays.size(); b++)
				if (dir.Dot(v.rays[b]) > cosLim) {
					any = true;
					if (mark)
						v.foreign[b] = 1;
				}
			hit += any;
		}
	}
}

} // namespace q1touch
