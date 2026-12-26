// The GPU's times and SteamVR's own rate out of its last frames, for the performance overlay (q1perfhud.cpp).
// Until 2026-12-26 the sums of GetCumulativeStats were divided by the frames an application had submitted: without a game
// there are none, and the overlay read 0 on the dashboard (#259). Nothing here but the arithmetic: test_frame_gpu.cpp.
#pragma once

#include <stdint.h>

struct GpuFrame
{
	uint32_t index = 0; //!< SteamVR's frame number
	double t = 0;       //!< s
	double app = 0, compositor = 0; //!< ms of GPU: the application's, SteamVR's
};

struct GpuFigures
{
	double app = 0, compositor = 0; //!< ms a frame, over the frames that are new
	double rate = 0;                //!< of SteamVR's own frames, a second; 0: not known (one frame or none)
	int frames = 0;
};

//! f: SteamVR's last frames, in any order; only those after `last` count, and last moves on to the newest. SteamVR started
//! again counts from 0: a newest frame below last begins anew.
inline GpuFigures GpuOf(const GpuFrame *f, int n, uint32_t &last)
{
	GpuFigures r;
	uint32_t newest = 0;
	for (int i = 0; i < n; i++)
		newest = f[i].index > newest ? f[i].index : newest;
	if (newest < last)
		last = 0;
	double from = 0, to = 0;
	for (int i = 0; i < n; i++) {
		if (f[i].index <= last)
			continue;
		if (!r.frames || f[i].t < from)
			from = f[i].t;
		if (!r.frames || f[i].t > to)
			to = f[i].t;
		r.app += f[i].app, r.compositor += f[i].compositor;
		r.frames++;
	}
	if (r.frames) {
		r.app /= r.frames, r.compositor /= r.frames;
		last = newest;
	}
	if (r.frames > 1 && to > from)
		r.rate = (r.frames - 1) / (to - from);
	return r;
}
