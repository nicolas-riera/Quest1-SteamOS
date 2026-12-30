// test_mango_msg.cpp: what mangoapp is told, and its picture's place in its window (mango_msg.h)
#undef NDEBUG
#include "mango_msg.h"

#include <cassert>
#include <cstdio>

int main()
{
	const MangoMsg m = MangoFrame(42, 13888888, 376, 300, 72);
	assert(m.type == 1 && m.version == 1 && m.pid == 42 && m.visibleNs == m.appNs && m.hz == 72 && !m.engine[0]);
	assert(MangoSize(0).w == 0 && MangoSize(9).h == MangoSize(4).h);

	uint32_t last = 0;
	const MangoSeen f[] = {{12, 2}, {10, 1}, {11, 1}, {13, 1}};
	auto v = MangoFrames(f, 4, last, 72);
	assert(v.size() == 3 && last == 12 && v[0] == v[1] && v[2] > 27000000 && v[2] < 28000000); // the one shown twice; the newest is not over
	assert(MangoFrames(f, 4, last, 72).empty());
	const MangoSeen late[] = {{13, 1}, {14, 2}, {15, 0}, {16, 1}, {17, 0}, {18, 1}}; // 15 was only late, 17 never shown
	v = MangoFrames(late, 3, last, 72);
	assert(v.size() == 2 && last == 14 && v[0] == v[1]);
	v = MangoFrames(late, 6, last, 72);
	assert(v.size() == 2 && last == 17 && v[0] == v[1] && v[0] < 14000000);
	const MangoSeen again[] = {{3, 1}, {4, 1}};
	assert(MangoFrames(again, 2, last, 90).size() == 1 && last == 3); // SteamVR counts from the start again
	assert(MangoFrames(nullptr, 0, last, 72).empty() && last == 3);

	const std::string c = MangoConf("preset=3");
	assert(c.compare(0, 9, "preset=3\n") == 0 && c.find("\ngpu_fan=0\n") != std::string::npos && c.find("fex_stats") == std::string::npos);
	assert(MangoConf("preset=4\n").find("\nfex_stats=") != std::string::npos);

	uint8_t px[4 * 6 * 5] = {};
	int x0, y0, x1, y1;
	assert(!MangoPart(px, 24, 6, 5, x0, y0, x1, y1));
	px[(2 * 6 + 1) * 4 + 3] = 9, px[(3 * 6 + 4) * 4 + 3] = 255, px[0] = 7; // (a colour without alpha is nothing)
	assert(MangoPart(px, 24, 6, 5, x0, y0, x1, y1) && x0 == 1 && y0 == 2 && x1 == 5 && y1 == 4);
	puts("mangoapp: told of the frames");
	return 0;
}
