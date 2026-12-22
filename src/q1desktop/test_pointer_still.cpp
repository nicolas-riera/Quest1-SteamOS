// test_pointer_still.cpp: the laser's moves that reach an app (pointer_still.h)
#include <cstdio>
#include "pointer_still.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main()
{
	PointerStill p;
	CHECK(p.move(0, 0)); // the first one, wherever it is
	CHECK(p.move(40, 371));
	int sent = 0;
	for (int i = 0; i < 480; i++) // ten seconds of a laser that lies still, then of one that trembles
		sent += p.move(40, 371);
	for (int i = 0; i < 480; i++)
		sent += p.move(40 + i % 3 - 1, 371 + i % 5 - 2);
	CHECK(sent == 0);
	CHECK(p.move(43, 371) && p.x == 43); // out of the square: to the exact place
	for (int x = 44; x < 140; x++) { // a slow move is followed, never more than the square behind
		p.move(x, 371);
		CHECK(x - p.x <= PointerStill::STILL_PX);
	}
	p.move(200, 200);
	CHECK(!p.move(201, 200) && p.move(201, 200, true)); // a click: where the laser is
	p.button(1, true);
	CHECK(p.move(202, 200) && !p.move(202, 200)); // a drag: every pixel, no repeat
	p.button(3, true);
	p.button(1, false);
	CHECK(p.move(203, 200));
	p.button(3, false);
	CHECK(!p.move(204, 200));
	printf("ok\n");
	return 0;
}
