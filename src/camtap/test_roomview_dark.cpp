// test_roomview_dark.cpp: roomview_dark.h. g++ -std=c++17 test_roomview_dark.cpp && ./a.out
#include "roomview_dark.h"

#include <cstdio>

static int fails = 0;
#define CHECK(x) \
	do { \
		if (!(x)) \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x), fails++; \
	} while (0)

int main()
{
	const int64_t frame = 33333333;
	int64_t t = 1000000000;
	uint32_t n = 40;
	{ // the setting off: never, whatever the ring does
		roomview::Dark d;
		for (int i = 0; i < 30; i++)
			CHECK(!d.Use(false, ++n, true, t += frame));
	}
	roomview::Dark d;
	CHECK(!d.Use(true, 0, false, t));     // no ring yet
	CHECK(!d.Use(true, n, true, t));      // an old picture in it is not one that comes
	CHECK(!d.Use(true, n, true, t += frame));
	CHECK(!d.Use(true, ++n, false, t += frame)); // the capture times alone (q1wmrd's)
	CHECK(d.Use(true, ++n, true, t += frame));
	for (int i = 0; i < 300; i++) // several rounds a picture, one missed now and then
		CHECK(d.Use(true, i % 3 && i % 50 ? n : ++n, true, t += frame / 3));
	// the hands' mode: none comes any more, the usual pictures within half a second; back with the controllers
	const int64_t end = t;
	while (d.Use(true, n, true, t += frame))
		CHECK(t - end < 600000000);
	CHECK(t - end >= 400000000);
	CHECK(d.Use(true, ++n, true, t += 5000000000));
	CHECK(!d.Use(false, ++n, true, t += frame)); // switched off: at once
	CHECK(!d.Use(true, n, true, t += frame) && d.Use(true, ++n, true, t += frame));
	printf(fails ? "test_roomview_dark: %d failure(s)\n" : "test_roomview_dark: ok\n", fails);
	return fails ? 1 : 0;
}
