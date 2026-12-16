// test_bounds_strip.c: quest1_bounds_strip.h against what SteamVR's fragment shader keeps: for quads of the bounds seen
// from random places, near, far, at a slant and partly behind the eye, every pixel it would draw is inside the band
// bounds_strip.vert draws, and the bands are a small part of the quads. Exits 0 when every check passes. Built and run
// by tests/test_native.py.
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

// no libm (tests/test_native.py links none): what the header and this test need of it
static float my_sqrt(float x)
{
	float r = x > 1 ? x : 1;
	for (int i = 0; i < 40 && x > 0; i++)
		r = 0.5f * (r + x / r);
	return x > 0 ? r : 0;
}
static float my_abs(float x) { return x < 0 ? -x : x; }
static float my_min(float a, float b) { return a < b ? a : b; }
#define abs my_abs
#define min my_min
#define float(x) ((float)(x)) // GLSL's conversion; a declaration's "float" has no parenthesis after it
#include "quest1_bounds_strip.h"
#undef float
#undef abs
#undef min

typedef struct
{
	float x, y, z;
} v3;
static v3 add(v3 a, v3 b, float k) { return (v3){a.x + k * b.x, a.y + k * b.y, a.z + k * b.z}; }
static float dot(v3 a, v3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static v3 cross(v3 a, v3 b) { return (v3){a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static v3 unit(v3 a) { return add((v3){0, 0, 0}, a, 1.0f / my_sqrt(dot(a, a))); }
static float rnd(float lo, float hi) { return lo + (hi - lo) * (float)rand() / (float)RAND_MAX; }
static v3 rnd3(float r) { return (v3){rnd(-r, r), rnd(-r, r), rnd(-r, r)}; }

#define VW 1500.0f // an eye's render
#define VH 1664.0f
#define P 1.05f // the projection's scale: ~87 degrees

int main(void)
{
	srand(5);
	long drawn = 0, missed = 0;
	double band = 0, whole = 0;
	for (int n = 0; n < 60000; n++) {
		// in the eye's space: x right, y up, the eye looks along -z; clip = (P x, P y, -, -z)
		const v3 m0 = rnd3(2.5f), dir = unit(rnd3(1)), m1 = add(m0, dir, rnd(0.1f, 3.0f));
		v3 acr = cross(dir, rnd3(1));
		if (dot(acr, acr) < 1e-4f)
			continue;
		acr = add((v3){0, 0, 0}, unit(acr), rnd(0.01f, 0.2f)); // over one unit of uv.y
		const float w0 = -m0.z, w1 = -m1.z, aw = -acr.z;
		float e0 = 0, e1 = 1;
		const bool gone = w0 < QBS_NEAR && w1 < QBS_NEAR;
		if (!gone && w0 < QBS_NEAR)
			e0 = qbs_cut(w0, w1);
		if (!gone && w1 < QBS_NEAR)
			e1 = 1.0f - qbs_cut(w1, w0);
		float h0 = 0, h1 = 0;
		if (!gone) {
			const v3 c0 = add(m0, add(m1, m0, -1), e0), c1 = add(m0, add(m1, m0, -1), e1);
			float dx = P * c1.x / -c1.z - P * c0.x / -c0.z, dy = P * c1.y / -c1.z - P * c0.y / -c0.z;
			const float len = my_sqrt(dx * dx + dy * dy);
			h0 = h1 = 0.5f;
			if (len > 1e-5f) {
				dx /= len;
				dy /= len;
				h0 = qbs_half(P * c0.x, P * c0.y, -c0.z, P * acr.x, P * acr.y, aw, dx, dy);
				h1 = qbs_half(P * c1.x, P * c1.y, -c1.z, P * acr.x, P * acr.y, aw, dx, dy);
				if (h0 >= 0.5f || h1 >= 0.5f)
					h0 = h1 = 0.5f; // as the shader
			}
		}
		for (int i = 0; i <= 40; i++)
			for (int j = 0; j <= 40; j++) {
				// half of the points near the middle, where the line is
				const float s = (float)i / 40, off = (j & 1 ? 1.0f : -1.0f) * 0.5f * ((float)j / 40) * ((float)j / 40);
				const v3 at = add(add(m0, add(m1, m0, -1), s), acr, off), du = add(m1, m0, -1);
				const float w = -at.z;
				if (w < 0.05f || my_abs(P * at.x) > w || my_abs(P * at.y) > w)
					continue; // not on the screen
				// the screen's change along the line and across it, then uv.y's over a pixel
				const float sx = VW / 2 * P, sy = VH / 2 * P;
				const float ux = sx * (du.x * w + at.x * du.z) / (w * w), uy = sy * (du.y * w + at.y * du.z) / (w * w);
				const float vx = sx * (acr.x * w + at.x * acr.z) / (w * w), vy = sy * (acr.y * w + at.y * acr.z) / (w * w);
				const float det = my_abs(ux * vy - uy * vx);
				if (det < 1e-3f)
					continue; // seen from its edge: no pixel
				const float px = my_sqrt(ux * ux + uy * uy) / det;
				whole += det * (double)j;
				const bool in = !gone && s >= e0 - 1e-4f && s <= e1 + 1e-4f &&
				                my_abs(off) <= h0 + (h1 - h0) * (e1 > e0 ? (s - e0) / (e1 - e0) : 0) + 1e-6f;
				if (in)
					band += det * (double)j;
				if (my_abs(off) >= 3.125f * px)
					continue; // SteamVR's shader discards it
				drawn++;
				if (!in) {
					if (missed++ < 5)
						printf("missed: quad %d at %.2f %+.4f, w %.2f, px %.4f, band %.4f-%.4f, cut %.2f-%.2f\n", n, s, off, w,
						       px, h0, h1, e0, e1);
				}
			}
	}
	printf("%ld points drawn by SteamVR's shader, %ld outside the bands; the bands: %.1f %% of the quads' pixels\n", drawn,
	       missed, 100 * band / whole);
	if (drawn < 100000 || missed || band > 0.5 * whole) {
		printf("FAIL\n");
		return 1;
	}
	printf("ok\n");
	return 0;
}
