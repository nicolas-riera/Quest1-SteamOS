// test_steamrt.c: quest1_steamrt.h, our files seen from inside Steam's container. Exits 0 when every check passes.
// Built and run by tests/test_native.py.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "quest1_steamrt.h"

static int failed;
#define CHECK(c) \
	do { \
		if (!(c)) { \
			printf("FAIL line %d: %s\n", __LINE__, #c); \
			failed = 1; \
		} \
	} while (0)

int main(void)
{
	char dir[] = "/tmp/q1steamrtXXXXXX", host[64], here[64], there[96], buf[256], tiny[8];
	if (!mkdtemp(dir))
		return 2;
	snprintf(host, sizeof(host), "%s/host", dir);
	snprintf(here, sizeof(here), "%s/lib.so", dir); // the path as the headset knows it
	snprintf(there, sizeof(there), "%s%s", host, dir);
	char cmd[256];
	snprintf(cmd, sizeof(cmd), "mkdir -p %s", there);
	CHECK(system(cmd) == 0);

	// in neither place: the path as it was, so that the error names it
	CHECK(q1_steamrt_path_at(here, host, buf, sizeof(buf)) == here);
	// in the container: only under the host's root
	snprintf(cmd, sizeof(cmd), "touch %s/lib.so", there);
	CHECK(system(cmd) == 0);
	const char *p = q1_steamrt_path_at(here, host, buf, sizeof(buf));
	CHECK(p == buf && !strncmp(p, host, strlen(host)) && !strcmp(p + strlen(host), here));
	// no room for it: not a cut path
	CHECK(q1_steamrt_path_at(here, host, tiny, sizeof(tiny)) == here);
	// on the headset itself: its own
	snprintf(cmd, sizeof(cmd), "touch %s", here);
	CHECK(system(cmd) == 0);
	CHECK(q1_steamrt_path_at(here, host, buf, sizeof(buf)) == here);
	// "none" (QUEST1_VKSHIM_LAYER) is not a path
	CHECK(!strcmp(q1_steamrt_path_at("none", host, buf, sizeof(buf)), "none"));

	snprintf(cmd, sizeof(cmd), "rm -r %s", dir);
	CHECK(system(cmd) == 0);
	if (!failed)
		printf("ok\n");
	return failed;
}
