// ovr_power.h: a trackingservice that starts again gets RUNNING, but not while the cameras could not start.
#include "ovr_power.h"

#include <stdio.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		int ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

int main(void)
{
	int owed = 0;
	CHECK("the boot: RUNNING, whatever the panels", ovr_client_came(1, 2, 0, &owed) && ovr_client_came(1, 2, 1, &owed) && !owed);
	CHECK("started again, panels on: RUNNING first", ovr_client_came(2, 2, 0, &owed) && !owed);
	CHECK("started again, panels off: owed", !ovr_client_came(2, 2, 1, &owed) && owed);
	CHECK("... not while they stay off", !ovr_running_due(2, 1, &owed) && owed);
	CHECK("... given once they are on", ovr_running_due(2, 0, &owed) && !owed);
	CHECK("... once", !ovr_running_due(2, 0, &owed));
	owed = 1;
	CHECK("a wake said RUNNING meanwhile: nothing more", !ovr_running_due(1, 0, &owed) && !owed);
	CHECK("asleep: left asleep", !ovr_client_came(3, 2, 0, &owed) && !owed);
	owed = 1;
	CHECK("asleep: still owed after it", !ovr_running_due(3, 0, &owed) && owed);
	CHECK("no --then: as before", !ovr_client_came(1, 0, 0, &owed));
	return failed != 0;
}
