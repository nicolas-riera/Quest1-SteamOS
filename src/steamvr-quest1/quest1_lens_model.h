// quest1_lens_model.h: the Quest 1 lens model of the driver's direct scanout (ComputeDistortion) and its inverse
// (ComputeInverseDistortion), as plain functions with no OpenVR or OpenXR types, so that test_lens_model.cpp builds
// them with any C++11 compiler, on any OS, without the SDKs or a headset.
#pragma once

#include <algorithm>
#include <cmath>

namespace q1lens {

// Quest 1 optics: Meta's runtime defaults (Oculus SDK LensConfig), docs/quest1-lens.md
static constexpr float kPanelW = 0.0594f, kPanelH = 0.0660f, kMetersPerTan = 0.0389f;
static constexpr float kLensToScreenX = 0.002986f, kLensToScreenY = -0.00272f;

inline float CatmullRom10(float rsq)
{
	static const float K[11] = {1.0f, 1.0374f, 1.0810f, 1.1330f, 1.1970f, 1.2754f,
	                            1.3771f, 1.5133f, 1.7018f, 1.9732f, 2.3000f};
	float fk = 10.0f * rsq;
	int k = (int)floorf(fk);
	k = k < 0 ? 0 : (k > 10 ? 10 : k);
	float t = fk - (float)k, p0, m0, p1, m1;
	if (k == 0) {
		p0 = 1.0f, m0 = K[1] - K[0], p1 = K[1], m1 = 0.5f * (K[2] - K[0]);
	} else if (k < 9) {
		p0 = K[k], m0 = 0.5f * (K[k + 1] - K[k - 1]), p1 = K[k + 1], m1 = 0.5f * (K[k + 2] - K[k]);
	} else if (k == 9) {
		p0 = K[9], m0 = 0.5f * (K[10] - K[8]), p1 = K[10], m1 = K[10] - K[9];
	} else {
		p0 = K[10], m0 = K[10] - K[9], p1 = p0 + m0, m1 = m0;
	}
	float omt = 1.0f - t;
	return (p0 * (1.0f + 2.0f * t) + m0 * t) * omt * omt + (p1 * (1.0f + 2.0f * omt) - m1 * omt) * t * t;
}

//! The eye's field of view as tangents: left and down negative.
struct Tangents {
	float left, right, up, down;
};

//! Where viewport point (u, v) of eye (0 left, 1 right) samples the eye texture, per channel (out[0] red, [1] green,
//! [2] blue). flip: QUEST1_DIRECT_FLIP's bits; shift: the panel's lens decentring in metres (quest1_lens_decenter.h).
inline void Distort(int eye, int flip, const float shift[2], const Tangents &t, float u, float v, float out[3][2])
{
	// (u, v) in the eye's output viewport, framebuffer orientation; the viewer sees it turned by
	// 180°. Then Meta's Quest 1 lens model (CatmullRom10, as Monado's quest1_hmd.c): panel point
	// relative to the lens centre in tan units, radial scale, per-channel chromatic scale, and
	// the tangents mapped to the eye texture (v down from the top of the projection).
	if (flip & 1)
		v = 1.0f - v;
	if (flip & 8)
		u = 1.0f - u;
	float pu = 1.0f - u, pv = 1.0f - v;
	float sx = eye == 0 ? -1.0f : 1.0f;
	// The panel's own lens alignment (Meta's calibration, quest1_lens_decenter.h) shifts the image in Meta's
	// frame (x right as pu, y up): it is taken off lensToScreen before the vertical mirror of bit 16
	float lensY = kLensToScreenY - shift[1];
	float x = ((pu - 0.5f) * kPanelW + sx * kLensToScreenX - shift[0]) / kMetersPerTan;
	float y = ((0.5f - pv) * kPanelH + (flip & 16 ? -lensY : lensY)) / kMetersPerTan;
	float rsq = x * x + y * y;
	float sc = CatmullRom10(rsq);
	const float chroma[3] = {0.996f - 0.007f * rsq, 1.0f, 1.006f + 0.020f * rsq};
	for (int c = 0; c < 3; c++) {
		float tx = x * sc * chroma[c], ty = y * sc * chroma[c];
		out[c][0] = (tx - t.left) / (t.right - t.left);
		out[c][1] = (t.up - ty) / (t.up - t.down);
		if (flip & 2)
			out[c][1] = 1.0f - out[c][1];
		if (flip & 8)
			out[c][0] = 1.0f - out[c][0];
	}
}

//! The viewport point res whose image forward(x, y, out) lands on (u, v): forward inverted. The lens model has no
//! closed-form inverse, so Newton's method on forward itself (finite-difference Jacobian), from (u, v) kept in the
//! viewport. Returns false when no point within 2e-5 is found in 30 steps (OpenVR allows it): texture points far
//! outside the lens's image, the corners beyond it.
template <class F> bool Invert(F forward, float u, float v, float res[2])
{
	// from (u, v) kept in the viewport: texture points far outside it (corners beyond the lens) start nearer
	float x = std::min(std::max(u, 0.0f), 1.0f), y = std::min(std::max(v, 0.0f), 1.0f);
	for (int i = 0; i < 30; i++) {
		float f[2], fx[2], fy[2];
		forward(x, y, f);
		const float ex = f[0] - u, ey = f[1] - v;
		if (std::fabs(ex) < 2e-5f && std::fabs(ey) < 2e-5f) {
			res[0] = x;
			res[1] = y;
			return true;
		}
		const float h = 1e-3f;
		forward(x + h, y, fx);
		forward(x, y + h, fy);
		const float j00 = (fx[0] - f[0]) / h, j01 = (fy[0] - f[0]) / h;
		const float j10 = (fx[1] - f[1]) / h, j11 = (fy[1] - f[1]) / h;
		const float det = j00 * j11 - j01 * j10;
		if (!(std::fabs(det) > 1e-9f))
			break;
		x -= (j11 * ex - j01 * ey) / det;
		y -= (j00 * ey - j10 * ex) / det;
		// gone far, or NaN/inf (comparisons, not std::isfinite, which -ffast-math builds may drop)
		if (!(std::fabs(x) <= 4.0f) || !(std::fabs(y) <= 4.0f))
			break;
	}
	return false;
}

} // namespace q1lens
