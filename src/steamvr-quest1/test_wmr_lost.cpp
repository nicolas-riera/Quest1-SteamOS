// wmr_lost.h: a lost WMR controller goes on and slows down, then moves over to an arm model that follows the head's
// position and heading (not its pitch) and swings with the controller's own pointing direction, without a headset.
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
	const V3 ahead = V3(0, -0.3, -1) * (1 / V3(0, -0.3, -1).Norm()); // the controller pointing ahead, a little down
	const double settled = 10 * Lost::kSettleS;
	{ // where it was at first; then on in its direction at first, not stopping dead
		Lost l;
		l.Start(10, p, V3(1, 0, 0), true, head, still, ahead);
		CHECK(Near(l.At(10, true, head, still, ahead), p));
		CHECK(l.At(10.05, true, head, still, ahead).x > p.x + 0.03);
	}
	{ // held still: it ends on the arm model (the elbow by the head, the forearm along the controller)
		Lost l;
		l.Start(0, p, V3(), true, head, still, ahead);
		const V3 arm = l.Arm(head, still, ahead);
		CHECK(Near(l.At(settled, true, head, still, ahead), arm, 1e-3));
		CHECK(fabs((arm - head).y - (Lost::kElbowY + ahead.y * Lost::kForearmM)) < 1e-9);
		// halfway there after kSettleS * ln 2
		const V3 half = l.At(Lost::kSettleS * log(2.0), true, head, still, ahead);
		CHECK(Near(half, (p + arm) * 0.5, 1e-6));
	}
	{ // the left hand's elbow on the left, the right one's on the right (heading 0: x is right)
		Lost left(true), right(false);
		const M3 level;
		CHECK(left.Arm(head, level, ahead).x < head.x && right.Arm(head, level, ahead).x > head.x);
	}
	{ // a fast swing goes no farther than kMaxTravelM, the head unknown (held in the room)
		Lost l;
		l.Start(0, p, V3(0, 0, -12), false, V3(), M3(), ahead);
		CHECK((l.At(5, false, head, still, ahead) - p).Norm() <= Lost::kMaxTravelM + 1e-9);
	}
	{ // settled, the wrist turns the controller to point up: it swings about the elbow by the forearm's length
		Lost l;
		l.Start(0, p, V3(), true, head, still, ahead);
		const V3 up(0, 1, 0);
		const V3 a = l.At(settled, true, head, still, ahead), b = l.At(settled, true, head, still, up);
		CHECK(Near(b - a, (up - ahead) * Lost::kForearmM, 1e-3));
	}
	{ // settled, the head turns round by 90 degrees: the elbow goes round with it, at the same distance
		Lost l;
		l.Start(0, p, V3(), true, head, still, ahead);
		const M3 turned = Rot(0, 0.3 + M_PI / 2, 0);
		const V3 elbow0 = l.At(settled, true, head, still, ahead) - ahead * Lost::kForearmM;
		const V3 elbow1 = l.At(settled, true, head, turned, ahead) - ahead * Lost::kForearmM;
		CHECK(Near(elbow1 - head, TurnY(elbow0 - head, M_PI / 2), 1e-3));
	}
	{ // the head turns at once after the loss: the start's difference to the arm turns with it
		Lost l;
		l.Start(0, p, V3(), true, head, still, ahead);
		const M3 turned = Rot(0, 0.3 + M_PI / 2, 0);
		const V3 q = l.At(0, true, head, turned, ahead);
		CHECK(Near(q - l.Arm(head, turned, ahead), TurnY(p - l.Arm(head, still, ahead), M_PI / 2)));
	}
	{ // the head nods and rolls: the controller does not move
		Lost l;
		l.Start(0, p, V3(), true, head, still, ahead);
		const V3 ref = l.At(1, true, head, still, ahead);
		CHECK(Near(l.At(1, true, head, still * Rot(0.5, 0, 0), ahead), ref, 1e-6));
		CHECK(Near(l.At(1, true, head, still * Rot(0, 0, 0.4), ahead), ref, 1e-6));
		// straight down: the heading from the head's x axis, still the same
		CHECK(Near(l.At(1, true, head, still * Rot(-M_PI / 2, 0, 0), ahead), ref, 1e-6));
	}
	{ // the head steps aside: so does the controller
		Lost l;
		l.Start(0, p, V3(), true, head, still, ahead);
		CHECK(Near(l.At(1, true, head + V3(0.3, 0, 0.1), still, ahead), l.At(1, true, head, still, ahead) + V3(0.3, 0, 0.1)));
	}
	{ // the head not known: held in the room (as before), its slowing down kept
		Lost l;
		l.Start(0, p, V3(0, 1, 0), false, V3(), M3(), ahead);
		CHECK(Near(l.At(3, true, head + V3(1, 0, 0), Rot(0, 1, 0), ahead), p + V3(0, Lost::kTauS, 0), 0.002));
	}
	printf(fails ? "test_wmr_lost: %d failure(s)\n" : "test_wmr_lost: ok\n", fails);
	return fails ? 1 : 0;
}
