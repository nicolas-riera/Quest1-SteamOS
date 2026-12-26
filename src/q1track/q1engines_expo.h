/* q1engines_expo.h: the hands' auto exposure step (q1engines_expo.c; docs/hand-tracking.md, "The hands' camera
 * exposure"). Pure, for test_q1engines_expo.c. */
#ifndef Q1ENGINES_EXPO_H
#define Q1ENGINES_EXPO_H
#include <math.h>

struct expo_pair {
	double exposure_s, gain;
};

#define EXPO_TARGET 200.0  /* the 98th percentile, of 255 */
#define EXPO_MEDIAN 110.0  /* the median that a light in view does not take the pictures below... */
#define EXPO_MEDIAN_S 0.0018 /* ...up to this duration at gain 1 */
#define EXPO_MIN_S 0.00005 /* 50 us */
#define EXPO_MAX_S 0.004   /* longer blurs a moving hand; the gain goes up beyond */
#define EXPO_MIN_GAIN 1.0
#define EXPO_MAX_GAIN 4.0

/* The next exposure from the last one and the pictures' 98th percentile: the product of duration and gain moved toward
 * the target (halved at once when the pictures clip), the gain used only beyond EXPO_MAX_S.
 * The median holds it from below: a window or the sun in view keeps the 98th percentile clipped whatever the setting, and the
 * exposure went down to its floor, with the hands black. Worn at a window, 2026-12-26, the left and right hand's time tracked:
 * 0.45 ms (median 60) 81 and 85 %, 0.9 ms (77) 88 and 100 %, 1.8 ms (115) 97 and 100 %, 3.6 ms (147) the same. */
static inline struct expo_pair expo_next(struct expo_pair now, int p50, int p98)
{
	double e = now.exposure_s * now.gain, k = p98 >= 250 ? 0.5 : sqrt(EXPO_TARGET / (p98 > 8 ? p98 : 8));
	k = k < 0.5 ? 0.5 : k > 1.25 ? 1.25 : k;
	double low = sqrt(EXPO_MEDIAN / (p50 > 8 ? p50 : 8));
	low = e * (low < 0.5 ? 0.5 : low > 1.25 ? 1.25 : low);
	low = low > EXPO_MEDIAN_S ? EXPO_MEDIAN_S : low;
	e *= k;
	e = e < low ? low : e;
	const double emin = EXPO_MIN_S * EXPO_MIN_GAIN, emax = EXPO_MAX_S * EXPO_MAX_GAIN;
	e = e < emin ? emin : e > emax ? emax : e;
	struct expo_pair r;
	r.gain = e > EXPO_MAX_S * EXPO_MIN_GAIN ? e / EXPO_MAX_S : EXPO_MIN_GAIN;
	r.exposure_s = e / r.gain;
	return r;
}
#endif
