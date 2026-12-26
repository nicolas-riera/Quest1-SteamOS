// wmr_leds.h: the WMR controllers' LED brightness, set at each frame set from the one that lit it, without a headset.
#include "wmr_leds.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

using namespace q1wmrleds;

static int fails = 0;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

//! what the cameras see of a LED at that distance (m): 160 DN at 1 m and brightness 100, measured 2026-12-20
static int Amplitude(double distance, int level)
{
	const double a = kLight * level / (distance * distance);
	return a > 250 ? 250 : (int)a;
}

//! How much of a flash 3 ms wide a 0.4 ms exposure gets, its phase e us from the middle: all of it within 1.3 ms, a
//! hundredth beyond (2026-12-20, worn: light 300 to 600 on it; beside it not found at all at brightness 150 to 399)
static double Covered(int e)
{
	double best = 0;
	for (const int k : {-11096, 0, 11096}) { // the train's three flashes
		const int a = std::abs(e + k);
		best = std::max(best, a <= 1300 ? 1 : a >= 1700 ? 0.01 : 1 - (a - 1300) / 400.0 * 0.99);
	}
	return best;
}

//! The phase followed over a run: the true one jumps as the clock's reading does, the controller leaves the cameras' view
//! now and then, the light is noisy. Says what share of the frame sets in view it was found in after each change.
struct PhaseRun
{
	Phase p;
	int truth = -16645, asked[3] = {0, 0, 0};
	uint32_t seed = 7;
	double Rnd() { return ((seed = seed * 1103515245u + 12345u) >> 8 & 0xffff) / 65536.0; }
	//! frames frame sets; in view or not; noise: the light's spread and the share of sightings lost all the same
	double Run(int frames, bool inView, double noise, int *worst = nullptr)
	{
		int seen = 0;
		for (int i = 0; i < frames; i++) {
			const int used = asked[2] ? asked[2] : -16645; // asked two frame sets before; 0: q1wmrd's own
			const double c = Covered(used - truth) * (1 + noise * (2 * Rnd() - 1));
			const bool s = inView && c > 0.2 && Rnd() >= noise / 4;
			seen += s;
			asked[2] = asked[1], asked[1] = asked[0], asked[0] = p.Step(used, s, s ? c : 0);
			if (worst && p.Kept()) // from the nearest of the train's flashes
				*worst = std::max(*worst, std::min({std::abs(p.Kept() - truth), std::abs(p.Kept() - truth - 11096),
				                                    std::abs(p.Kept() - truth + 11096)}));
		}
		return (double)seen / frames;
	}
};

static void TestPhase()
{
	{ // on it from the start: kept there
		PhaseRun r;
		int worst = 0;
		CHECK(r.Run(900, true, 0, &worst) > 0.99);
		CHECK(worst <= 700);
	}
	// off by 1 ms (in, at the edge), 3.3 ms (the jump of 2026-12-20), 5 ms, either way: found and centred in 3 s
	for (const int off : {1000, -1000, 3300, -3300, 5000, -5000}) {
		PhaseRun r;
		r.Run(150, true, 0);
		r.truth += off;
		r.Run(90, true, 0);
		int worst = 0;
		const double after = r.Run(300, true, 0, &worst);
		printf("test_wmr_leds: phase off by %+d us: found in %.0f %% of the frame sets 3 s on, %d us from the middle at worst\n",
		       off, after * 100, worst);
		CHECK(after > 0.99);
		CHECK(worst <= 900);
	}
	{ // out of sight for 3 s, the phase as it was: found again at once
		PhaseRun r;
		r.Run(150, true, 0);
		r.Run(90, false, 0);
		CHECK(r.Run(6, true, 0) >= 4 / 6.0);
		CHECK(r.Run(300, true, 0) > 0.99);
	}
	{ // a minute of noisy light (+-30 %) and sightings lost (7 %): no walk away from the middle
		PhaseRun r;
		r.Run(150, true, 0);
		int worst = 0;
		const double s = r.Run(1800, true, 0.3, &worst);
		printf("test_wmr_leds: phase in noise: found in %.0f %%, %d us from the middle at worst\n", s * 100, worst);
		CHECK(s > 0.9);
		CHECK(worst <= 1000);
	}
	{ // the clock's reading drifts 20 ms away in 5 minutes (67 us a second: the drift read worn is 10 to 17), beyond the
	  // range: the train's next flash taken, still found
		PhaseRun r;
		r.Run(150, true, 0);
		int seen = 0;
		for (int i = 0; i < 9000; i++) {
			if (i % 45 == 0)
				r.truth -= 100;
			seen += r.Run(1, true, 0) > 0;
		}
		printf("test_wmr_leds: phase drifting 20 ms in 5 min: found in %.1f %%, kept at %.1f ms\n", seen / 90.0, r.p.Kept() / 1000.0);
		CHECK(seen > 9000 * 0.99);
		CHECK(r.p.Kept() >= -16645 - 12000 && r.p.Kept() <= -16645 + 12000);
	}
	{ // the clock's reading moves on while out of sight, then it comes back: found within 1.5 s
		PhaseRun r;
		r.Run(150, true, 0);
		r.Run(60, false, 0);
		r.truth -= 3300;
		r.Run(45, true, 0);
		CHECK(r.Run(300, true, 0) > 0.99);
	}
}

//! a PS VR2 Sense: one flash a cycle, so a phase past its range stops there and is not put on a train's next flash
static void TestOneFlash()
{
	Phase p(5000, 0), train;
	p.Step(-15000, true, 1), train.Step(-15000, true, 1);
	for (int i = 0; i < 400; i++) { // the light always better later
		const int a = p.Step(p.Kept() + (i % 2 ? 700 : -700), true, i % 2 ? 1 : 0.5);
		CHECK(a >= -20000 && a <= -10000);
	}
	CHECK(p.Kept() == -10000 - Phase::kDither);
	for (int i = 0; i < 400; i++) // and back when it is better earlier
		p.Step(p.Kept() + (i % 2 ? 700 : -700), true, i % 2 ? 0.5 : 1);
	CHECK(p.Kept() == -20000 + Phase::kDither);
	p.Reset();
	CHECK(p.Kept() == 0 && p.Step(-15000, true, 1) >= -20000);

	// The clock's reading jumps while it is worn: 5 ms either side were too few (2026-12-26, on a pair: it stayed at the end, half
	// the LEDs seen). A flash of 2.1 ms, the light what the exposure got of it.
	for (const int jump : {4000, 7000, -7000, 10000}) {
		Phase q(Phase::kRange, 0);
		int asked[3] = {-15000, -15000, -15000}, late = 0;
		double light = 0;
		for (int i = 0; i < 1200; i++) {
			const int best = i < 200 ? -15000 : -15000 + jump, used = asked[2];
			const double l = std::max(0.0, std::min(1.0, (1250 - fabs(used - best)) / 400.0));
			asked[2] = asked[1], asked[1] = asked[0], asked[0] = q.Step(used, l > 0.1, l);
			if (i >= 900)
				late += l > 0.1, light += l / 300;
		}
		CHECK(late > 285 && light > 0.8);
	}
}

int main()
{
	TestOneFlash();
	TestPhase();
	// the packet that lights a frame set was asked for two frame sets before: the loop must not hunt
	for (const double d : {0.3, 0.5, 0.8, 1.2, 2.0}) {
		Brightness b;
		int asked[3] = {kStart, kStart, kStart}, settled = -1;
		for (int i = 0; i < 40; i++) {
			const int lit = asked[2], a = Amplitude(d, lit);
			asked[2] = asked[1], asked[1] = asked[0], asked[0] = b.Seen(a, lit);
			const double want = kTarget * d * d / kLight, best = want < kMin ? kMin : want > kMax ? kMax : want;
			if (fabs(asked[0] - best) > 1 + 0.15 * best)
				settled = -1;
			else if (settled < 0)
				settled = i;
		}
		CHECK(settled >= 0 && settled <= 6); // 0.2 s, saturated at first or not
	}
	// in the dead band: kept
	Brightness b;
	CHECK(b.Seen((int)(kTarget * 1.05), kStart) == kStart);
	// lost: kept for half a second, then one brightness and no other (SAFETY: never in turns, it pulsed, 2026-12-20)
	for (int i = 0; i < 12; i++)
		b.Seen(Amplitude(0.15, b.Value()), b.Value());
	const int near = b.Value();
	CHECK(near < 10);
	for (int i = 1; i < kMisses; i++)
		CHECK(b.Missed() == near);
	for (int i = 0; i < 300; i++)
		CHECK(b.Missed() == kLost);
	// the brightness that lit the frame set not known: the last asked for
	b.Reset();
	CHECK(b.Seen((int)(kTarget / 2), 0) == 2 * kStart && b.Value() == 2 * kStart);
	printf(fails ? "test_wmr_leds: %d failure(s)\n" : "test_wmr_leds: ok\n", fails);
	return fails ? 1 : 0;
}
