// wmr_pad.h: the reference controller's trackpad as the Touch's A and B (X and Y), touched and clicked, by its half.
#include "wmr_pad.h"

#include <cstdio>

using q1wmrpad::Halves;

static int fails = 0;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

int main()
{
	Halves p;
	CHECK(!p.Touched(Halves::LOWER) && !p.Touched(Halves::UPPER));
	p.Update(true, -0.6f); // the lower half: A
	CHECK(p.Touched(Halves::LOWER) && !p.Touched(Halves::UPPER));
	CHECK(p.Clicked(Halves::LOWER, true) && !p.Clicked(Halves::UPPER, true));
	CHECK(!p.Clicked(Halves::LOWER, false));
	p.Update(true, 0.1f); // across the middle, within the hysteresis: still A
	CHECK(p.Touched(Halves::LOWER));
	p.Update(true, 0.5f); // the upper half: B
	CHECK(p.Touched(Halves::UPPER) && !p.Touched(Halves::LOWER));
	CHECK(p.Clicked(Halves::UPPER, true));
	p.Update(true, -0.1f); // back over the middle, within the hysteresis: still B
	CHECK(p.Touched(Halves::UPPER));
	p.Update(false, 0); // let go: neither
	CHECK(!p.Touched(Halves::LOWER) && !p.Touched(Halves::UPPER) && !p.Clicked(Halves::LOWER, true));
	p.Update(true, 0.05f); // touched again just above the middle: B at once, by its side
	CHECK(p.Touched(Halves::UPPER));
	p.Update(false, 0);
	p.Update(true, -0.05f);
	CHECK(p.Touched(Halves::LOWER));
	if (fails)
		return 1;
	printf("test_wmr_pad: ok\n");
	return 0;
}
