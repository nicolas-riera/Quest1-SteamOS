// Unit test of q1_webtrim.h (tests/test_native.py): which programs are the web UIs, and the limit from the dashboard.
#include <assert.h>
#include <stdio.h>

#include "q1_webtrim.h"

static int runs(long pid)
{
	return pid == 42;
}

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
	// a game wants more: at once, up to what it asked, and not while the dashboard is seen (but for its start: q1_memguard.c)
	assert(webtrim_step(1, 0, 700, 700 * mb, 300, 900) == 500 * mb); // all that is missing in one step
	assert(webtrim_step(1, 0, 700, 700 * mb, 300, 1200) == 300 * mb); // or all that there is
	assert(webtrim_step(1, 0, 890, 700 * mb, 300, 900) == (700 - WEBTRIM_STEP_MB) * mb);
	assert(webtrim_step(1, 0, 900, 700 * mb, 300, 900) == -1);
	assert(webtrim_step(0, 0, 700, 700 * mb, 300, 900) == -1);
	assert(webtrim_step(1, 0, WEBTRIM_WANTED_MAX_MB, 700 * mb, 300, 999999) == -1); // a file that says anything
	assert(webtrim_step(1, 0, low, 700 * mb, 300, -5) == -1);
	assert(webtrim_wanted("1500\n", "42\n", runs) == 1500 && webtrim_wanted("1500\n", NULL, runs) == 1500);
	assert(webtrim_wanted("1500\n", "43\n", runs) == 0); // killed with Steam: its files are still there
	assert(webtrim_wanted(NULL, "42\n", runs) == 0 && webtrim_wanted("", NULL, runs) == 0);
	// the web UIs go before a game is ended, once, and only unseen while a game runs
	assert(webaway_ends(1, 1, 0, 300, 0, 0, 0, 1) && webaway_ends(1, 1, 0, 150, 3, WEBAWAY_FAULTS, 0, 0) && webaway_ends(1, 1, 0, WEBAWAY_NOW_MB - 1, 0, 0, 0, 0));
	assert(webaway_ends(1, 1, 0, 250, 0, 0, WEBAWAY_BRAKED_S, 0));
	// little memory, and nothing read back: it fits
	assert(!webaway_ends(1, 1, 0, 150, 3, WEBAWAY_FAULTS - 1, WEBAWAY_BRAKED_S - 1, 0) && !webaway_ends(1, 1, 0, 150, 2.5, 900, 0, 0));
	assert(!webaway_ends(1, 1, 1, 9, 9, 900, 99, 1) && !webaway_ends(1, 0, 0, 9, 9, 900, 99, 1) && !webaway_ends(0, 1, 0, 9, 9, 900, 99, 1));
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
	// Pistol Whip on 2026-12-27, as the guard saw it each 10 s until the watchdog: ended within 20 s of the first of these, not after 60
	static const struct { long mb; double faults; } whip[] = {{329, 426}, {311, 1138}, {283, 1058}, {267, 2079}, {271, 2013}, {251, 3608}};
	double since = 0, ended = 0;
	for (double t = 100; t < 160 && !ended; t += 0.5) {
		const int k = (int)((t - 100) / 10);
		since = mire_since(since, t, whip[k].mb, whip[k].faults);
		ended = since && t - since >= MIRE_S ? t : 0;
	}
	assert(ended == 125);
	// what works stays: Steam as it starts, YouTube over a stream, a game's burst as a level loads
	assert(!mire_since(1, 50, 1500, 5000) && !mire_since(1, 50, 300, 700) && !mire_since(1, 50, 191, 450));
	since = mire_since(0, 10, 300, 1500);
	assert(since == 10 && mire_since(since, 20, 300, 1500) == 10 && !mire_since(since, 20.5, 300, 900));
	puts("ok");
	return 0;
}
