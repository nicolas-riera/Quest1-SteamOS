// Unit test of art.h (tests/test_native.py).
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "art.h"

int main()
{
	const double sizes[][2] = {{2560, 1440}, {2048, 614}, {720, 720}, {361, 515}, {64, 64}, {1, 4000}};
	for (auto &s : steam_slots())
		for (auto &p : sizes) {
			const Place a = place(p[0], p[1], s.w, s.h);
			assert(std::fabs(a.w / a.h - p[0] / p[1]) < 1e-6 * p[0] / p[1]); // never stretched
			assert(std::fabs(a.x * 2 + a.w - s.w) < 1e-6 && std::fabs(a.y * 2 + a.h - s.h) < 1e-6); // centred
			if (a.whole)
				assert(a.w <= s.w + 1e-6 && a.h <= s.h + 1e-6);
			else {
				assert(a.w >= s.w - 1e-6 && a.h >= s.h - 1e-6);
				assert(s.w * s.h / (a.w * a.h) >= .8 - 1e-6); // a fifth cut at most
			}
		}
	assert(!place(360, 515, 600, 900).whole && !place(2560, 1440, 920, 430).whole && !place(2048, 614, 1920, 620).whole);
	assert(place(2560, 1440, 1920, 620).whole && place(720, 720, 600, 900).whole);
	for (auto &s : steam_slots())
		assert(s.from.size() >= 4); // with any one cover, every place has a picture
	assert(!strcmp(tile_kinds()[0], "landscape"));
	puts("ok");
	return 0;
}
