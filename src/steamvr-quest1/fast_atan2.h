// atan2 to about 1e-5 rad without a libm call or a branch, so that a loop over it runs four at a time (the depth grid's cells
// in stereo_dense.cpp, the passthrough provider's lattice in ../camtap/ptprovider.cpp).
#pragma once

#include <math.h>

static inline float FastAtan2(float y, float x)
{
	const float ax = fabsf(x), ay = fabsf(y);
	const float mx = ax > ay ? ax : ay, mn = ax > ay ? ay : ax;
	const float z = mn / (mx + 1e-30f), z2 = z * z;
	const float a = z * (0.9998660f + z2 * (-0.3302995f + z2 * (0.1801410f + z2 * (-0.0851330f + 0.0208351f * z2))));
	const float b = 1.57079633f - a, c = ay > ax ? b : a, d = 3.14159265f - c, e = x < 0 ? d : c, f = -e;
	return y < 0 ? f : e;
}
