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
	assert(!webtrim_is_web("/steamwebhelper/steam", "steamwebhelper")); // the folder's name does not count

	assert(webtrim_high(0, 0, 300) == -1);                      // shown: no limit
	assert(webtrim_high(1, WEBTRIM_AFTER_S - 1, 300) == -1);    // just hidden: not yet
	assert(webtrim_high(1, WEBTRIM_AFTER_S, 300) == 300LL << 20); // hidden for long enough
	for (unsigned i = 0; i < sizeof(WEBTRIM_UNITS) / sizeof(*WEBTRIM_UNITS); i++)
		assert(WEBTRIM_UNITS[i].high_mb >= 128);
	puts("ok");
	return 0;
}
