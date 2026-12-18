// Unit test of wmr_mode.h: what a WMR controller does to the hands / controllers switch.
// g++ -std=c++17 test_wmr_mode.cpp && ./a.out
#include <cstdio>

#include "wmr_mode.h"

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
	// manual switch (the user's setting, 2026-12-18): the hands came on while the WMR controller was away; it connects
	CHECK(WmrBringsControllersBack(true, false, true, false));
	// manual switch, hands asked from the quick menu while it stays connected: they stay
	CHECK(!WmrBringsControllersBack(true, false, true, true));
	// automatic switch: never the hands while one is connected
	CHECK(WmrBringsControllersBack(true, true, true, true));
	CHECK(WmrBringsControllersBack(true, true, true, false));
	// none connected, or already the controllers: nothing to do
	CHECK(!WmrBringsControllersBack(true, true, false, true));
	CHECK(!WmrBringsControllersBack(true, false, false, true));
	CHECK(!WmrBringsControllersBack(false, false, true, false));
	// re-arming the switch to the hands once no controller is left: a WMR controller counts as listed
	CHECK(WmrRearmsNoController(false, true));
	CHECK(WmrRearmsNoController(true, false));
	CHECK(!WmrRearmsNoController(false, false));
	printf(fails ? "test_wmr_mode: %d failure(s)\n" : "test_wmr_mode: ok\n", fails);
	return fails ? 1 : 0;
}
