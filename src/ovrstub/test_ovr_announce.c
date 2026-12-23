/* ovr_announce.h: a controller is announced once its calibration is there. */
#include "ovr_announce.h"

#include <stdio.h>

static int fails;
#define CHECK(what, ok) do { if (!(ok)) { printf("FAILED: %s\n", what); fails++; } } while (0)

/* seconds until the announcement, when the file comes after `file_at` seconds (-1: never) */
static int announced_after(int file_at)
{
	int seen = 0, waited = 0;
	for (int s = 0; s < 100; s++)
		if (ovr_announce_due(file_at >= 0 && s >= file_at, &seen, &waited))
			return s;
	return -1;
}

int main(void)
{
	CHECK("known already: at once, as before", announced_after(0) == 0);
	CHECK("a new installation, the file a second later: after it, once complete", announced_after(1) == 2);
	CHECK("a slow radio", announced_after(9) == 10);
	CHECK("no calibration at all: announced in the end", announced_after(-1) == OVR_CAL_WAIT_S - 1);
	int seen = 0, waited = 0;
	ovr_announce_due(0, &seen, &waited);
	CHECK("not at the first sight of a file that is being written", !ovr_announce_due(1, &seen, &waited));
	CHECK("a file that goes starts again", !ovr_announce_due(0, &seen, &waited) && seen == 0);
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
