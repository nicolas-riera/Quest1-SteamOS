// quest1_vrlink_role.h: the hand of each controller vrlink shows the PC, the WMR controllers' included.
#include "quest1_vrlink_role.h"

#include <stdio.h>

static int fails;
#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                             \
			fails++;                                                                                       \
		}                                                                                                      \
	} while (0)

int main(void)
{
	CHECK(quest1_vrlink_role("Oculus Quest (Left Controller)", "x") == LEFT);
	CHECK(quest1_vrlink_role("Knuckles Right", NULL) == RIGHT);
	// 2026-12-20: the WMR controllers were OTHER, so vrlink gave the PC no identity for them
	CHECK(quest1_vrlink_role("WindowsMR: 0x045E/0x065B", "QUEST1-WMR-Left") == LEFT);
	CHECK(quest1_vrlink_role("WindowsMR: 0x045E/0x066A", "QUEST1-WMR-Right") == RIGHT);
	CHECK(quest1_vrlink_role("WindowsMR: 0x045E/0x065D", NULL) == OTHER);
	CHECK(quest1_vrlink_role("Some tracker", "LHR-Left") == OTHER); // only our own serials
	CHECK(quest1_vrlink_role(NULL, NULL) == OTHER);
	printf(fails ? "test_vrlink_role: %d failure(s)\n" : "test_vrlink_role: ok\n", fails);
	return fails ? 1 : 0;
}
