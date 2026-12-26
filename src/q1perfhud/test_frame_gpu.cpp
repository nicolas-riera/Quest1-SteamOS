// GpuOf (frame_gpu.h): the overlay's GPU times and rate, with a game and without, and SteamVR started again.
#include "frame_gpu.h"

#include <cmath>
#include <cstdio>

static int fails;
#define CHECK(c) ((c) ? (void)0 : (void)(fails++, printf("line %d: %s\n", __LINE__, #c)))
static bool Near(double a, double b) { return std::fabs(a - b) < 0.01; }

int main()
{
	GpuFrame f[64];
	auto fill = [&](uint32_t newest, double hz, double app, double comp) { // newest first, as SteamVR gives them
		for (int i = 0; i < 64; i++)
			f[i] = {newest - i, 100 + (newest - i) / hz, app, comp};
	};
	uint32_t last = 0;
	fill(1000, 90, 0, 4.8); // the user's case: the dashboard alone, no application
	GpuFigures g = GpuOf(f, 64, last);
	CHECK(g.frames == 64 && Near(g.compositor, 4.8) && g.app == 0 && Near(g.rate, 90) && last == 1000);
	fill(1045, 90, 9.5, 2.5); // half a second later, in a game: the new frames only
	f[63].compositor = 500;   // (an old one)
	g = GpuOf(f, 64, last);
	CHECK(g.frames == 45 && Near(g.app, 9.5) && Near(g.compositor, 2.5) && Near(g.rate, 90));
	g = GpuOf(f, 64, last); // nothing new: the headset is not worn
	CHECK(g.frames == 0 && g.app == 0 && g.compositor == 0 && g.rate == 0 && last == 1045);
	fill(1046, 90, 1, 2);
	g = GpuOf(f, 64, last);
	CHECK(g.frames == 1 && g.rate == 0 && Near(g.compositor, 2)); // one frame says no rate
	fill(80, 72, 0, 3); // SteamVR started again
	g = GpuOf(f, 64, last);
	CHECK(g.frames == 64 && Near(g.rate, 72) && last == 80);
	last = 7;
	CHECK(GpuOf(f, 0, last).frames == 0);
	printf(fails ? "%d failed\n" : "ok\n", fails);
	return fails != 0;
}
