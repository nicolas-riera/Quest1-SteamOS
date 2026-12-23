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

	/* two paired for the left hand, both ways round, and one for the right */
	const struct ovr_ctl l[] = {{"a2", 1, 1}, {"d4", 1, 0}, {"59", 2, 1}}, r[] = {{"d4", 1, 0}, {"59", 2, 0}, {"a2", 1, 1}};
	CHECK("the connected one of two", ovr_pick(l, 3, 1, "") == 0 && ovr_pick(r, 3, 1, "") == 2);
	CHECK("whatever was there before", ovr_pick(l, 3, 1, "d4") == 0 && ovr_pick(l, 3, 1, "a2") == 0);
	CHECK("the other hand has its own", ovr_pick(l, 3, 2, "") == 2 && ovr_pick(r, 3, 2, "59") == 1);
	const struct ovr_ctl on[] = {{"a2", 1, 1}, {"d4", 1, 1}}, off[] = {{"a2", 2, 0}, {"d4", 2, 0}};
	CHECK("both connected, or none: it stays", ovr_pick(on, 2, 1, "a2") == 0 && ovr_pick(on, 2, 1, "d4") == 1 &&
	                                               ovr_pick(off, 2, 2, "a2") == 0 && ovr_pick(off, 2, 2, "d4") == 1);
	CHECK("no controller for the hand", ovr_pick(off, 2, 1, "") == -1 && ovr_pick(off, 0, 2, "") == -1);

	CHECK("trackingservice ended: its OVRRemoteService with it", ovr_remote_gone(2410, 2410));
	CHECK("one that had not found ours either", ovr_remote_gone(7408, 0));
	CHECK("another client's end: trackingservice's own stays", !ovr_remote_gone(2300, 2410));
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
