// Unit test of q1_webtrim.h (tests/test_native.py): which programs are the web UIs, and the limit from the dashboard.
#include <assert.h>
#include <stdio.h>

#include "q1_webtrim.h"

int main(void)
{
	assert(webtrim_is_web("/home/steamos/.local/share/Steam/steamrtarm64/steamwebhelper", "steamwebhelper"));
	assert(webtrim_is_web("/opt/steamvr/bin/linuxarm64/vrwebhelper/vrwebhelper", "vrwebhelper"));
	assert(webtrim_is_web("/x/steamwebhelper (deleted)", "steamwebhelper")); // replaced by an update while it runs
	assert(!webtrim_is_web("/home/steamos/.local/share/Steam/steamrtarm64/steam", "steamwebhelper"));
	assert(!webtrim_is_web("/x/steamwebhelper.sh", "steamwebhelper"));
	assert(!webtrim_is_web("/x/steamwebhelper2", "steamwebhelper"));
	assert(webtrim_is_web("/opt/steamvr/tools/vrlink/bin/linuxarm64/vrlink", "vrlink"));
	assert(!webtrim_is_web("/steamwebhelper/steam", "steamwebhelper")); // the folder's name does not count

	const long long mb = 1LL << 20;
	const long low = WEBTRIM_BELOW_MB - 1;
	const double long_ago = WEBTRIM_AFTER_S;
	assert(webtrim_step(0, 0, low, 700 * mb, 300) == -1);                       // shown: never
	assert(webtrim_step(1, long_ago - 1, low, 700 * mb, 300) == -1);            // just hidden: not yet
	assert(webtrim_step(1, long_ago, WEBTRIM_BELOW_MB, 700 * mb, 300) == -1);   // enough memory: a stream starts
	assert(webtrim_step(1, long_ago, low, 700 * mb, 300) == (700 - WEBTRIM_STEP_MB) * mb); // a small step only
	assert(webtrim_step(1, long_ago, low, 310 * mb, 300) == 300 * mb);          // never under what it keeps
	assert(webtrim_step(1, long_ago, low, 300 * mb, 300) == -1);
	assert(webtrim_step(1, long_ago, low, 200 * mb, 0) == -1);                  // the stream's client: never
	for (unsigned i = 0; i < sizeof(WEBTRIM_UNITS) / sizeof(*WEBTRIM_UNITS); i++)
		assert(!WEBTRIM_UNITS[i].keep_mb || WEBTRIM_UNITS[i].keep_mb >= 128);
	puts("ok");
	return 0;
}
