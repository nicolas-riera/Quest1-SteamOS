// The GPU's time a frame, and SteamVR's own rate out of its last frames, for the performance overlay (q1perfhud.cpp).
//
// SteamVR's own GPU times say little here (#259). GetCumulativeStats has none without a game, so the overlay read 0 on the dashboard until
// 2026-12-26. Those of its last frames, shown since, miss most of the work: a Quest game's own (Encore draws it on another queue) and the
// picture put together by Monado. In Beat Saber they said 0.3 ms for the game and 0.1 for SteamVR, with the GPU 70 % busy, which is
// 9.7 ms of each 13.9 (2026-12-27). The kernel counts all of it, whoever asked for it.
// Nothing here but the arithmetic: test_frame_gpu.cpp.
#pragma once

#include <stdint.h>

//! ms of GPU a frame: its busy share in %, and the frames a second. 0: not known
inline double GpuMsAFrame(double busy, double fps)
{
	return busy > 0 && fps > 0 ? busy * 10 / fps : 0;
}

struct FrameAt
{
	uint32_t index = 0; //!< SteamVR's frame number
	double t = 0;       //!< s
};

//! SteamVR's own frames a second, 0: not known (one frame or none). f: its last frames, in any order; only those after `last` count, and last
//! moves on to the newest. SteamVR started again counts from 0: a newest frame below last begins anew.
inline double RateOf(const FrameAt *f, int n, uint32_t &last)
{
	uint32_t newest = 0;
	for (int i = 0; i < n; i++)
		newest = f[i].index > newest ? f[i].index : newest;
	if (newest < last)
		last = 0;
	double from = 0, to = 0;
	int frames = 0;
	for (int i = 0; i < n; i++) {
		if (f[i].index <= last)
			continue;
		from = !frames || f[i].t < from ? f[i].t : from;
		to = !frames || f[i].t > to ? f[i].t : to;
		frames++;
	}
	if (frames)
		last = newest;
	return frames > 1 && to > from ? (frames - 1) / (to - from) : 0;
}
