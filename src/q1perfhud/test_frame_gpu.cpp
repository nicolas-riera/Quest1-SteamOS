// frame_gpu.h: the overlay's GPU time a frame, and SteamVR's rate, with new frames, with none, and SteamVR started again.
#include "frame_gpu.h"

#include <cmath>
#include <cstdio>

static int fails;
#define CHECK(c) ((c) ? (void)0 : (void)(fails++, printf("line %d: %s\n", __LINE__, #c)))
static bool Near(double a, double b) { return std::fabs(a - b) < 0.01; }

int main()
{
	CHECK(Near(GpuMsAFrame(70, 72), 9.72)); // Beat Saber in Encore: SteamVR said 0.3 and 0.1
	CHECK(Near(GpuMsAFrame(100, 90), 11.11)); // never more than the frame
	CHECK(Near(GpuMsAFrame(41, 90), 4.56)); // the dashboard alone
	CHECK(GpuMsAFrame(0, 72) == 0 && GpuMsAFrame(50, 0) == 0);

	FrameAt f[64];
	auto fill = [&](uint32_t newest, double hz) { // newest first, as SteamVR gives them
		for (int i = 0; i < 64; i++)
			f[i] = {newest - i, 100 + (newest - i) / hz};
	};
	uint32_t last = 0;
	fill(1000, 90);
	CHECK(Near(RateOf(f, 64, last), 90) && last == 1000);
	fill(1045, 90);
	f[63].t = 7; // (an old one)
	CHECK(Near(RateOf(f, 64, last), 90) && last == 1045);
	CHECK(RateOf(f, 64, last) == 0 && last == 1045); // nothing new: the headset is not worn
	fill(1046, 90);
	CHECK(RateOf(f, 64, last) == 0 && last == 1046); // one frame says no rate
	fill(80, 72); // SteamVR started again
	CHECK(Near(RateOf(f, 64, last), 72) && last == 80);
	CHECK(RateOf(f, 0, last) == 0);
	printf(fails ? "%d failed\n" : "ok\n", fails);
	return fails != 0;
}
