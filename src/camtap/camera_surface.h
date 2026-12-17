// A camera's mesh (an inverse distance per vertex, ../steamvr-quest1/camera_views.h) made into one soft surface, for roomview_gpu.h.
//
// The depth is 2 degrees a vertex and often wrong by a vertex or two at the edge of things; fingers are thinner than that. Whatever
// cuts the camera's picture along such a depth makes holes in hands and leaves pieces of them on the desk (user, worn, three times,
// 2026-12-17; docs/passthrough.md, "One soft surface"). So nothing is cut. Near things are made wider here than they are: the picture
// of a hand lies whole, with a margin, on a part of the surface that has the hand's distance, and goes over to what is behind it
// around that. What a wrong depth does then is to bend the room a bit beside a hand, not to break the hand.
#pragma once

#include <stdint.h>

#include <algorithm>

#include "../steamvr-quest1/quest1_camera_ring.h"

class CameraSurface
{
public:
	static const int kCols = Q1CAM_VIEW_COLS, kRows = Q1CAM_VIEW_ROWS, kVerts = kCols * kRows;
	struct Params
	{
		int speck = 1;         //!< a near thing at most twice this many vertices wide is a wrong match, not a thing
		int margin = 1;        //!< vertices (2 degrees) around a near thing that get its distance too: the depth's outline may be that much inside
		int ramp = 4;          //!< and then twice this many to go over to the distance behind it: a camera 8 cm from the eye sees a hand 30 cm
		                       //!< away 9 degrees off the wall behind it, and a steeper surface folds over itself
		float nearer = 0.7f;   //!< the share of a change taken each picture, when something comes nearer
		float farther = 0.25f; //!< and when it goes: what is seen of a moving hand keeps the hand's distance, and the depth's noise is not seen
	};

	//! vertex: kVerts inverse distances (camera_views.h) of the next picture -> the surface's, in the same unit
	const uint16_t *Build(const uint16_t *vertex)
	{
		for (int i = 0; i < kVerts; i++)
			z_[i] = vertex[i];
		Extreme<false>(p_.speck), Extreme<true>(p_.speck), Extreme<true>(p_.margin + p_.ramp);
		const int a = (p_.ramp + 1) / 2; // two means, together as wide as the ramp: smooth at both ends
		Mean(a), Mean(p_.ramp - a);
		for (int i = 0; i < kVerts; i++) {
			const float d = z_[i] - kept_[i];
			kept_[i] += first_ ? d : d * (d > 0 ? p_.nearer : p_.farther);
			out_[i] = (uint16_t)(kept_[i] + 0.5f);
		}
		first_ = false;
		return out_;
	}
	void Reset() { first_ = true; }
	Params &Settings() { return p_; }

private:
	Params p_;
	float z_[kVerts], t_[kVerts], kept_[kVerts] = {};
	uint16_t out_[kVerts];
	bool first_ = true;

	// each value -> the most (or the least) within r vertices each way; a row at a time, so that the compiler does several vertices at once
	template <bool kMost>
	void Extreme(int r)
	{
		const auto of = [](float a, float b) { return kMost ? (a > b ? a : b) : (a < b ? a : b); };
		for (; r > 0; r--) { // r times the next ones
			for (int y = 0; y < kRows; y++) {
				const float *q = &z_[y * kCols];
				float *o = &t_[y * kCols];
				o[0] = of(q[0], q[1]), o[kCols - 1] = of(q[kCols - 1], q[kCols - 2]);
				for (int x = 1; x + 1 < kCols; x++)
					o[x] = of(q[x], of(q[x - 1], q[x + 1]));
			}
			for (int y = 0; y < kRows; y++) {
				const float *b = &t_[y * kCols], *a = y ? b - kCols : b, *c = y + 1 < kRows ? b + kCols : b;
				for (int x = 0; x < kCols; x++)
					z_[y * kCols + x] = of(b[x], of(a[x], c[x]));
			}
		}
	}

	// the mean over 2 r + 1 vertices each way; past the picture's edge its last ones
	void Mean(int r)
	{
		if (r < 1)
			return;
		const float k = 1.0f / (2 * r + 1);
		for (int y = 0; y < kRows; y++) {
			const float *q = &z_[y * kCols];
			float s = 0;
			for (int x = -r; x <= r; x++)
				s += q[std::max(0, x)];
			for (int x = 0; x < kCols; x++) {
				t_[y * kCols + x] = s * k;
				s += q[std::min(kCols - 1, x + r + 1)] - q[std::max(0, x - r)];
			}
		}
		for (int y = 0; y < kRows; y++) {
			float *o = &z_[y * kCols];
			std::fill(o, o + kCols, 0.0f);
			for (int v = y - r; v <= y + r; v++) {
				const float *q = &t_[std::max(0, std::min(kRows - 1, v)) * kCols];
				for (int x = 0; x < kCols; x++)
					o[x] += q[x] * k;
			}
		}
	}
};
