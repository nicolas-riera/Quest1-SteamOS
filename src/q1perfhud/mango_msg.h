// mango_msg.h: what gamescope tells mangoapp, and where its picture is in its window (mangoapp.h; test_mango_msg.cpp)
//
// mangoapp is the Steam Frame's performance overlay (MangoHud, MIT: github.com/flightlessmango/MangoHud, src/app/mangoapp_proto.h at e1430aba). gamescope
// sends it a System V message for each frame, and it draws one picture for the messages that are there.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <vector>

struct MangoMsg
{
	long type; //!< the queue's, 1
	uint32_t version;
	uint32_t pid;
	uint64_t visibleNs; //!< the frame before was on show for so long
	uint8_t fsr, sharpness;
	uint64_t appNs;
	uint64_t latencyNs; //!< ~0: not known
	uint32_t width, height; //!< mangoapp makes its window as large
	uint16_t hz;
	uint8_t flags;
	char engine[40];
	uint8_t upscaler, wanted; //!< 0: none
} __attribute__((packed));
static_assert(sizeof(long) != 8 || (offsetof(MangoMsg, visibleNs) == 16 && offsetof(MangoMsg, latencyNs) == 34 && offsetof(MangoMsg, engine) == 53 &&
                                    sizeof(MangoMsg) == 95),
              "mangoapp_proto.h's layout");

inline MangoMsg MangoFrame(uint32_t pid, uint64_t ns, uint32_t w, uint32_t h, uint32_t hz)
{
	MangoMsg m;
	memset(&m, 0, sizeof(m));
	m.type = m.version = 1;
	m.pid = pid;
	m.visibleNs = m.appNs = ns;
	m.latencyNs = ~0ull;
	m.width = w, m.height = h, m.hz = (uint16_t)hz;
	return m;
}

//! The window that holds a level's picture, no larger: mangoapp draws on the CPU here, 65 % of one for 1280 x 800 ten times a second (2026-12-29)
struct MangoWindow
{
	uint32_t w, h;
};
inline MangoWindow MangoSize(int level)
{
	static const MangoWindow at[] = {{0, 0}, {96, 48}, {1280, 40}, {376, 300}, {376, 660}};
	return at[std::max(0, std::min(4, level))];
}

//! For how long each of SteamVR's last frames was on show, in ns, oldest first: `presents` of the panels' periods. Only those after `last`, which moves on,
//! and not the newest, still on show. A game's frame that is a little late is counted twice for the one before and never for itself: our layer shows it in
//! its own time (quest1_compose.c, "took the newest finished one"), so each has its period. Beat Saber: 71 different pictures a second, and a third of the
//! frames counted that way (2026-12-29).
struct MangoSeen
{
	uint32_t index, presents;
};
inline std::vector<uint64_t> MangoFrames(const MangoSeen *f, int n, uint32_t &last, double hz)
{
	std::vector<MangoSeen> v(f, f + std::max(0, n));
	std::sort(v.begin(), v.end(), [](const MangoSeen &a, const MangoSeen &b) { return a.index < b.index; });
	if (!v.empty() && v.back().index < last) // SteamVR started again
		last = 0;
	std::vector<uint64_t> r;
	for (size_t i = 0; i + 1 < v.size(); i++) {
		if (v[i].index <= last)
			continue;
		last = v[i].index;
		const bool taken = v[i + 1].index == v[i].index + 1 && !v[i + 1].presents;
		uint32_t n = v[i].presents;
		if (!n && i && v[i - 1].index == v[i].index - 1 && v[i - 1].presents > 1)
			n = 1;
		else if (n > 1 && taken)
			n--;
		if (n && hz > 0) // (0: never shown)
			r.push_back((uint64_t)(n * 1e9 / hz));
	}
	return r;
}

//! Steam's file for mangoapp, and what it sets by itself on a Frame (it knows one by a device that this headset has not), or this headset cannot tell.
//! The frames come in bursts: over its own half a second, 72 of them a second read 69 to 75
inline std::string MangoConf(const std::string &steams)
{
	return steams + "\ngpu_voltage=0\ngpu_power_limit=0\ngpu_efficiency=0\ngpu_fan=0\ngpu_junction_temp=0\ngpu_mem_temp=0\ngpu_mem_clock=0\n"
	                "gpu_power=0\ncpu_power=0\nram_temp=0\nnetwork=\nfps_sampling_period=1000\n" +
	       (steams.find("preset=4") == std::string::npos ? "" : "fex_stats=status+apptype+hotthreads+jitload+sigbus+smc+softfloat\n");
}

//! The part of a picture (BGRA) that anything was drawn into; false: nothing
inline bool MangoPart(const uint8_t *px, int stride, int w, int h, int &x0, int &y0, int &x1, int &y1)
{
	x0 = w, y0 = h, x1 = y1 = 0;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			if (px[(size_t)y * stride + (size_t)x * 4 + 3]) {
				x0 = std::min(x0, x), x1 = std::max(x1, x + 1);
				y0 = std::min(y0, y), y1 = std::max(y1, y + 1);
			}
	return x1 > x0;
}
