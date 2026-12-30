// quest1_veil.h: the picture behind SteamVR's menu is as dark as the eye's own veil over it made it, and at once itself again without one.
#include <stdio.h>
#include <stdlib.h>

#include "quest1_veil.h"

#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                        \
			exit(1);                                                                                       \
		}                                                                                                      \
	} while (0)

static double dec(double c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
static double enc(double l) { return l <= 0.0031308 ? l * 12.92 : 1.055 * pow(l, 1 / 2.4) - 0.055; }
static double by(struct q1_veil_by b, double c) { return fmax(c * b.gain - b.off, c * b.least); } // as the shaders do
static int none(struct q1_veil_by b) { return b.gain == 1 && b.off == 0 && b.least == 1; }

int main(void)
{
	static struct q1_veil v;
	const uint64_t t = 5000000000ull;
	CHECK(none(q1_veil_by(&v, t))); // none was ever asked for
	double worst[2] = {0};
	for (int a = 1; a <= 100; a++) {
		q1_veil_asked(&v, (float)a / 100, t);
		const struct q1_veil_by b = q1_veil_by(&v, t + 1);
		for (int c = 0; c < 256; c++) // against Monado's own composition, in linear light
			worst[a > 70] = fmax(worst[a > 70], fabs(255 * enc(dec(c / 255.0) * (1 - a / 100.0)) - 255 * by(b, c / 255.0)));
	}
	printf("the veil: %.2f of 255 off at the most, %.2f over 0.7 of black\n", worst[0], worst[1]); // (SteamVR's: 0.58)
	CHECK(worst[0] < 0.6 && worst[1] < 2.4);
	q1_veil_asked(&v, 0.58f, t);
	CHECK(!none(q1_veil_by(&v, t + 200000000ull)));   // vrcompositor's slowest frames
	CHECK(none(q1_veil_by(&v, t + Q1_VEIL_NS + 1)));  // no eye any more: the menu is closed
	q1_veil_asked(&v, 0, t);
	CHECK(none(q1_veil_by(&v, t + 1)));               // closed, something else still drawn
	q1_veil_asked(&v, 7, t);
	CHECK(by(q1_veil_by(&v, t + 1), 1) < 1e-6);
	q1_veil_asked(&v, -1, t);
	CHECK(none(q1_veil_by(&v, t + 1)));
	return 0;
}
