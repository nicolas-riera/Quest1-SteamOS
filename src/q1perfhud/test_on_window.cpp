// test_on_window.cpp: where the overlay goes on a window (on_window.h)
#undef NDEBUG
#include "on_window.h"

#include <cassert>
#include <cstdio>

int main()
{
	int x, y;
	OnWindow(3, 331, 1280, 10, 10, x, y);
	assert(x == 10 && y == 10);
	OnWindow(2, 1000, 1280, 4, 3, x, y);
	assert(x == 140 && y == 0);
	OnWindow(2, 1280, 1000, 0, 0, x, y); // wider than the window: from its left edge
	assert(x == 0 && y == 0);
	puts("on_window: at the window's corner");
	return 0;
}
