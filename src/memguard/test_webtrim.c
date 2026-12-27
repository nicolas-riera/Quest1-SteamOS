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
	assert(webtrim_step(0, 0, low, 700 * mb, 300, 0) == -1);                       // shown: never
	assert(webtrim_step(1, long_ago - 1, low, 700 * mb, 300, 0) == -1);            // just hidden: not yet
	assert(webtrim_step(1, long_ago, WEBTRIM_BELOW_MB, 700 * mb, 300, 0) == -1);   // enough memory: a stream starts
	assert(webtrim_step(1, long_ago, low, 700 * mb, 300, 0) == (700 - WEBTRIM_STEP_MB) * mb); // a small step only
	assert(webtrim_step(1, long_ago, low, 310 * mb, 300, 0) == 300 * mb);          // never under what it keeps
	assert(webtrim_step(1, long_ago, low, 300 * mb, 300, 0) == -1);
	assert(webtrim_step(1, long_ago, low, 200 * mb, 0, 0) == -1);                  // the stream's client: never
	// a game wants more: at once, up to what it asked. Shown or hidden, memguard asks for that with webtrim_trim_now
	assert(!webtrim_trim_now(0, 0, WEBTRIM_GAME_MB, 0) && webtrim_trim_now(1, 0, WEBTRIM_GAME_MB, 0));
	assert(webtrim_trim_now(0, 1500, 700, 0) && webtrim_trim_now(1, 1500, 700, 0));
	assert(webtrim_step(webtrim_trim_now(0, 1500, 700, 0), 0, 700, 700 * mb, 150, 1500) == 150 * mb);
	assert(webtrim_step(webtrim_trim_now(0, 0, WEBTRIM_GAME_MB, 0), 0, WEBTRIM_GAME_MB, 700 * mb, 300, 0) == -1);
	// no game, dashboard shown, less than 1500 MB: trim now, and keep what a web UI keeps without a game
	assert(webtrim_trim_now(0, 0, WEBTRIM_GAME_MB - 1, 0) && !webtrim_trim_now(0, 0, WEBTRIM_GAME_MB, 0));
	assert(!webtrim_trim_now(0, 0, 700, 1) && webtrim_trim_now(1, 0, 700, 1)); // a stream: only while hidden
	assert(webtrim_step_wanted(0, WEBTRIM_GAME_MB - 1, 0) == WEBTRIM_GAME_MB);
	assert(webtrim_step_wanted(0, WEBTRIM_GAME_MB, 0) == 0 && webtrim_step_wanted(0, 700, 1) == 0);
	assert(webtrim_step_wanted(900, 700, 1) == 900); // a game's ask is not dropped because a stream runs
	assert(webtrim_step(webtrim_trim_now(0, 0, 1064, 0), 0, 1064, 376 * mb, 300,
			    webtrim_step_wanted(0, 1064, 0)) == 300 * mb);
	assert(webtrim_step(webtrim_trim_now(0, 0, 1064, 0), 0, 1064, 162 * mb, 200,
			    webtrim_step_wanted(0, 1064, 0)) == -1); // already under what it keeps
	assert(webtrim_step(webtrim_trim_now(0, 0, 1064, 1), 0, 1064, 376 * mb, 300,
			    webtrim_step_wanted(0, 1064, 1)) == -1); // a stream, dashboard shown
	assert(webtrim_step(1, 0, 700, 700 * mb, 300, 900) == 500 * mb); // all that is missing in one step
	assert(webtrim_step(1, 0, 700, 700 * mb, 300, 1200) == 300 * mb); // or all that there is
	assert(webtrim_step(1, 0, 890, 700 * mb, 300, 900) == (700 - WEBTRIM_STEP_MB) * mb);
	assert(webtrim_step(1, 0, 900, 700 * mb, 300, 900) == -1);
	assert(webtrim_step(0, 0, 700, 700 * mb, 300, 900) == -1);
	assert(webtrim_step(1, 0, WEBTRIM_WANTED_MAX_MB, 700 * mb, 300, 999999) == -1); // a file that says anything
	assert(webtrim_step(1, 0, low, 700 * mb, 300, -5) == -1);
	// Steam's games, by the arguments of the process it starts them with
#define IS_GAME(cmd) webtrim_is_game(cmd, sizeof(cmd) - 1)
	assert(IS_GAME("/x/steam-launch-wrapper\0--\0/x/reaper\0SteamLaunch\0AppId=620980\0--\0/x/proton\0"));
	assert(!IS_GAME("/x/reaper\0SteamLaunch\0AppId=250820\0--\0/opt/steamvr/vrstartup\0")); // SteamVR
	assert(!IS_GAME("/x/reaper\0SteamLaunch\0AppId=353370\0--\0/x/streaming_client\0"));   // Steam Link
	assert(!IS_GAME("/x/reaper\0SteamLaunch\0AppId=620980\0--\0/x/vrlink\0"));             // a stream of a game
	assert(!IS_GAME("/x/reaper\0SteamLaunch\0AppId=3000000000\0--\0/usr/local/bin/encore\0")); // Encore's window
	assert(!IS_GAME("/x/steam\0-gamepadui\0"));
	assert(!IS_GAME("/x/game\0AppId=620980\0")); // not under Steam's launcher
	assert(!IS_GAME("/x/reaper\0SteamLaunch\0AppId=")); // cut off
	assert(!webtrim_is_game("", 0)); // a kernel thread, or a process that ended
	for (unsigned i = 0; i < sizeof(WEBTRIM_UNITS) / sizeof(*WEBTRIM_UNITS); i++)
		assert(!WEBTRIM_UNITS[i].keep_mb || WEBTRIM_UNITS[i].keep_mb >= 128);
	for (unsigned i = 0; i < sizeof(WEBTRIM_UNITS) / sizeof(*WEBTRIM_UNITS); i++) // less for a game, and never one without the other
		assert(!WEBTRIM_UNITS[i].keep_mb == !WEBTRIM_UNITS[i].game_keep_mb && WEBTRIM_UNITS[i].game_keep_mb <= WEBTRIM_UNITS[i].keep_mb);
	assert(WEBTRIM_GAME_MB <= WEBTRIM_WANTED_MAX_MB);
	// a game that takes memory faster than what is cold is compressed makes room itself, down to what it works with, until there is some
	assert(gamebrake_high(0, 1200, GAMEBRAKE_BELOW_MB, 1100 * mb) == -1);
	assert(gamebrake_high(0, 1200, GAMEBRAKE_BELOW_MB - 1, 1100 * mb) == (1100 - GAMEBRAKE_STEP_MB) * mb);
	assert(gamebrake_high(1, 1200, GAMEBRAKE_UNTIL_MB - 1, 1100 * mb) == (1100 - GAMEBRAKE_STEP_MB) * mb); // no going back and forth
	assert(gamebrake_high(1, 1200, GAMEBRAKE_UNTIL_MB, 1100 * mb) == -1);
	assert(gamebrake_high(1, 1200, 50, (GAMEBRAKE_KEEP_MB + 10) * mb) == GAMEBRAKE_KEEP_MB * mb);
	assert(gamebrake_high(1, 1200, 50, GAMEBRAKE_KEEP_MB * mb) == -1);
	assert(gamebrake_high(1, 0, 50, 1100 * mb) == -1); // no game: Steam is never held back
	// little memory: the two games of 2026-12-26 stay (5.7 GB of swap free, 45 storage faults a second), and what is a danger ends as soon as before
	assert(!low_ends(2, 2, 5700, 45) && !low_ends(5, 2, 5700, 45));
	assert(low_ends(2, 2, 5700, LOW_FAULTS) && low_ends(2, 2, LOW_SWAP_MB - 1, 0) && low_ends(LOW_LONG_S, 2, 5700, 0));
	assert(!low_ends(1.5, 2, 0, 9999));
	puts("ok");
	return 0;
}
