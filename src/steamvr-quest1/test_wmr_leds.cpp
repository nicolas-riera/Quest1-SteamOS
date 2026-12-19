// wmr_leds.h: the WMR controllers' LED brightness loop (Microsoft's law), without a headset.
#include "wmr_leds.h"

#include <cstdio>
#include <cstring>

using namespace q1wmrleds;

static int fails = 0;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

static uint8_t img[480][640];

//! a round blob of peak v (flat top of radius flat), on a background bg
static void Spot(int cx, int cy, int v, int flat)
{
	for (int y = cy - 3 - flat; y <= cy + 3 + flat; y++)
		for (int x = cx - 3 - flat; x <= cx + 3 + flat; x++) {
			const double d = sqrt((double)(x - cx) * (x - cx) + (y - cy) * (y - cy)) - flat;
			const int p = d <= 0 ? v : (int)(v / (1 + d * d));
			if (p > img[y][x])
				img[y][x] = (uint8_t)p;
		}
}

static void TestBlobs()
{
	memset(img, 10, sizeof(img));
	Spot(100, 100, 150, 0); // a small LED
	Spot(300, 200, 255, 3); // a saturated one: a plateau, one blob
	Spot(3, 3, 255, 0);     // on the edge: left out
	img[400][500] = 30;     // under kMinPeak: noise
	Blob b[16];
	const int n = FindBlobs(&img[0][0], 640, 480, 640, b, 16);
	CHECK(n == 2);
	CHECK(b[0].x == 100 && b[0].y == 100 && b[0].amplitude == 140);
	CHECK(abs(b[1].x - 300) <= 3 && abs(b[1].y - 200) <= 3 && b[1].amplitude > 200);
	CHECK(FindBlobs(&img[0][0], 640, 480, 640, b, 1) == 1); // never more than asked
}

static void TestOwner()
{
	Place pl[2];
	pl[0] = {true, 100, 100, 60};
	pl[1] = {true, 180, 100, 60};
	CHECK(Owner({110, 100, 50}, pl) == 0);
	CHECK(Owner({150, 100, 50}, pl) == 1); // in both: the nearer
	CHECK(Owner({400, 400, 50}, pl) == -1); // a lamp far from both
	pl[0].in = false;
	CHECK(Owner({130, 100, 50}, pl) == 1);
	// the place's size follows the distance
	CHECK(PlaceRadius(190, 0.3) > PlaceRadius(190, 1.5));
	// at 30 cm: the ring (6 cm) in it, the other controller held 20 cm away not
	CHECK(PlaceRadius(280, 0.3) > 280 * 0.06 / 0.3 && PlaceRadius(280, 0.3) < 280 * 0.2 / 0.3);
}

static void TestProject()
{
	Cam c;
	c.f = 190, c.cx = 320, c.cy = 240, c.ok = true;
	// a camera looking forward (head -z) with OpenCV axes: x right, y down, z forward
	c.R[0][0] = 1, c.R[1][1] = -1, c.R[2][2] = -1;
	double px, py, depth;
	const double ahead[3] = {0, 0, -0.5};
	CHECK(c.Project(ahead, px, py, depth) && fabs(px - 320) < 1e-6 && fabs(py - 240) < 1e-6 && fabs(depth - 0.5) < 1e-9);
	const double right[3] = {0.1, 0.1, -0.5}; // right and up: right and above the centre
	CHECK(c.Project(right, px, py, depth) && px > 320 && py < 240);
	const double behind[3] = {0, 0, 0.5};
	CHECK(!c.Project(behind, px, py, depth));
	c.ok = false;
	CHECK(!c.Project(ahead, px, py, depth));
}

static void TestBrightness()
{
	Brightness b;
	std::vector<int> none, a;
	CHECK(b.Value() == kStart);
	// saturated blobs: down in proportion, until the target
	for (int i = 0; i < 20; i++) {
		a.assign(9, std::min(250, (int)(b.Value() * 1.2))); // the amplitude follows the brightness
		b.Step(a);
	}
	CHECK(fabs(b.Value() * 1.2 - kTarget) / kTarget < kTolerance + 0.02);
	// within the tolerance: kept
	const int v = b.Value();
	a.assign(5, (int)(kTarget * 1.05));
	CHECK(b.Step(a) == v);
	// none seen: kept (its LEDs turned away must not end at 399)
	CHECK(b.Step(none) == v);
	// too dim: up, by kMaxRise a step at most, to 399 at most
	a.assign(4, 10);
	CHECK(b.Step(a) == (int)(v * kMaxRise));
	for (int i = 0; i < 30; i++)
		b.Step(a);
	CHECK(b.Value() == kMax);
	// far too bright: down, but not under kMin
	a.assign(3, 250);
	for (int i = 0; i < 60; i++)
		b.Step(a);
	CHECK(b.Value() == kMin);
	b.Reset();
	CHECK(b.Value() == kStart);
	// lost by the tracking: the levels in turn, each for kLostSteps measures, round and round
	for (int round = 0; round < 2; round++)
		for (int l = 0; l < Brightness::kLostCount; l++)
			for (int s = 0; s < Brightness::kLostSteps; s++)
				CHECK(b.Lost() == Brightness::kLostLevels[l]);
	// found again: it goes on from the level it was found at, and a new loss sweeps from the first level
	b.Lost(), b.Lost(), b.Lost(), b.Lost(); // 80
	a.assign(3, kTarget);
	CHECK(b.Step(a) == 80);
	CHECK(b.Lost() == Brightness::kLostLevels[0]);
	std::vector<int> m = {5, 1, 3, 2};
	CHECK(Median(m) == 2.5);
}

int main()
{
	TestBlobs();
	TestOwner();
	TestProject();
	TestBrightness();
	if (fails)
		return 1;
	printf("test_wmr_leds: ok\n");
	return 0;
}
