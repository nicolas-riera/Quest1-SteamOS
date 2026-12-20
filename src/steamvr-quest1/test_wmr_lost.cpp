// wmr_lost.h: a lost WMR controller goes on and slows down, then keeps its place with the head (its position and
// heading, not its pitch), without a headset.
#include "wmr_lost.h"

#include <cstdio>

using namespace q1wmrlost;

static int fails = 0;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

static bool Near(const V3 &a, const V3 &b, double tol = 1e-6) { return (a - b).Norm() < tol; }
static M3 Rot(double x, double y, double z) { return q1opt::Exp(V3(x, y, z)); }

int main()
{
	const V3 head(0, 1.6, 0), p(0.2, 1.3, -0.4);
	const M3 still = Rot(0, 0.3, 0);
	{ // where it was at first; then on in its direction, slowing down, and stopped after a second
		Lost l;
		l.Start(10, p, V3(1, 0, 0), true, head, still);
		CHECK(Near(l.At(10, true, head, still), p));
		const V3 a = l.At(11, true, head, still), b = l.At(12, true, head, still);
		CHECK(Near(a, p + V3(Lost::kTauS, 0, 0), 0.002));
		CHECK(Near(a, b, 0.001));
		CHECK(l.At(10.05, true, head, still).x > p.x + 0.03); // it did not stop dead
	}
	{ // a fast swing goes no farther than kMaxTravelM
		Lost l;
		l.Start(0, p, V3(0, 0, -12), true, head, still);
		CHECK((l.At(5, true, head, still) - p).Norm() <= Lost::kMaxTravelM + 1e-9);
	}
	{ // still: the head turns round by 90 degrees, the controller turns round with it, at the same distance
		Lost l;
		l.Start(0, p, V3(), true, head, still);
		const V3 q = l.At(1, true, head, Rot(0, 0.3 + M_PI / 2, 0));
		CHECK(Near(q, head + TurnY(p - head, M_PI / 2)));
		CHECK(fabs((q - head).Norm() - (p - head).Norm()) < 1e-9);
	}
	{ // the head nods and rolls: the controller does not move
		Lost l;
		l.Start(0, p, V3(), true, head, still);
		CHECK(Near(l.At(1, true, head, still * Rot(0.5, 0, 0)), p, 1e-6));
		CHECK(Near(l.At(1, true, head, still * Rot(0, 0, 0.4)), p, 1e-6));
		// straight down: the heading from the head's x axis, still the same
		CHECK(Near(l.At(1, true, head, still * Rot(-M_PI / 2, 0, 0)), p, 1e-6));
	}
	{ // the head steps aside: so does the controller
		Lost l;
		l.Start(0, p, V3(), true, head, still);
		CHECK(Near(l.At(1, true, head + V3(0.3, 0, 0.1), still), p + V3(0.3, 0, 0.1)));
	}
	{ // the head not known: held in the room (as before), its slowing down kept
		Lost l;
		l.Start(0, p, V3(0, 1, 0), false, V3(), M3());
		CHECK(Near(l.At(3, true, head + V3(1, 0, 0), Rot(0, 1, 0)), p + V3(0, Lost::kTauS, 0), 0.002));
	}
	printf(fails ? "test_wmr_lost: %d failure(s)\n" : "test_wmr_lost: ok\n", fails);
	return fails ? 1 : 0;
}
