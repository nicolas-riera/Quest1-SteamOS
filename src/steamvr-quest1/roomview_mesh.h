// Where the vertices of the roomview's depth mesh sit on the sphere around the head (camera.cpp, BuildMesh).
//
// 2026-12-17: the mesh was a regular sphere, 3.75 degrees between vertices everywhere, half of them behind the head. A
// depth edge is as wide as a triangle, and vrcompositor takes at most 64 KB of vertices at once (more crashed it,
// docs/passthrough.md, "The nose side, and the ease"), so the vertices now sit where the eyes can look: 2.25 degrees
// apart there, up to 13 elsewhere, for fewer vertices than before. (2.25 degrees is the depth grid's cell.)
//
// Same topology as before: rings x segments, vertex = ring * (segments + 1) + segment; the direction of (theta, phi) is
// (sin theta cos phi, cos theta, sin theta sin phi): theta 0 is up, phi 270 degrees is forward (-z), 0 and 360 the right.
#pragma once

#include <math.h>
#include <stdint.h>

#include <algorithm>
#include <vector>

struct RoomviewMeshLayout
{
	static constexpr float kFine = 2.25f, kCoarse = 13.0f;
	static constexpr float kSide = 63, kUp = 56, kDown = 63; //!< degrees of fine mesh around straight ahead
	std::vector<float> theta, phi; //!< radians, rising, from 0 to pi and from 0 to 2 pi

	RoomviewMeshLayout()
	{
		theta = Spread(0, 90 - kUp, 90 + kDown, 180);
		phi = Spread(0, 270 - kSide, 270 + kSide, 360);
	}
	int Rings() const { return (int)theta.size() - 1; }
	int Segments() const { return (int)phi.size() - 1; }
	size_t Vertices() const { return theta.size() * phi.size(); }

	//! The cell a direction (unit) falls in and where in it: vertex (ring, seg) weighs (1 - fr)(1 - fs)
	void Locate(const float d[3], int &ring, float &fr, int &seg, float &fs) const
	{
		float ph = atan2f(d[2], d[0]);
		if (ph < 0)
			ph += 2 * (float)M_PI;
		Find(theta, acosf(std::max(-1.0f, std::min(1.0f, d[1]))), ring, fr);
		Find(phi, ph, seg, fs);
	}

private:
	// a to b and c to d coarse, b to c fine (degrees in, radians out), the ends exact
	static std::vector<float> Spread(float a, float b, float c, float d)
	{
		std::vector<float> v;
		auto part = [&](float from, float to, float step) {
			const int n = std::max(1, (int)ceilf((to - from) / step - 1e-3f));
			for (int i = 0; i < n; i++)
				v.push_back((from + (to - from) * i / n) * (float)M_PI / 180);
		};
		part(a, b, kCoarse), part(b, c, kFine), part(c, d, kCoarse);
		v.push_back(d * (float)M_PI / 180);
		return v;
	}
	static void Find(const std::vector<float> &v, float x, int &i, float &f)
	{
		i = (int)(std::upper_bound(v.begin(), v.end(), x) - v.begin()) - 1;
		i = std::max(0, std::min((int)v.size() - 2, i));
		f = std::max(0.0f, std::min(1.0f, (x - v[i]) / (v[i + 1] - v[i])));
	}
};
