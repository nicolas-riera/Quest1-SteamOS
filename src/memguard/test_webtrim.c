// Unit test of q1_webtrim.h (tests/test_native.py): which programs are the web UIs, and the limit from the dashboard.
#include <assert.h>
#include <stdio.h>

#include "q1_vrcold.h"
#include "q1_webtrim.h"

static int runs(long pid)
{
	return pid == 42;
}

int main(void)
{
	// SteamVR's cold memory: once a game has loaded, and only what is worth it
	assert(vrcold_high(0, -1, 200ll << 20) < 0 && vrcold_high(19, -1, 200ll << 20) < 0 && vrcold_high(20, -1, 200ll << 20) == 48ll << 20);
	assert(vrcold_high(500, 60, 200ll << 20) < 0 && vrcold_high(500, 120, 200ll << 20) == 48ll << 20 && vrcold_high(500, 120, 80ll << 20) < 0);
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
	// a game wants more: at once, up to what it asked, while the dashboard has stayed shown since it started
	assert(!webtrim_trim_now(0, 0, 0) && webtrim_trim_now(1, 0, 0));
	assert(!webtrim_trim_now(0, 0, WEBTRIM_GAME_MB - 1)); // no game: a shown dashboard is not trimmed for short memory
	assert(webtrim_trim_now(0, 1500, 0) && webtrim_trim_now(1, 1500, 0));
	assert(webtrim_step(webtrim_trim_now(0, 1500, 0), 0, 700, 700 * mb, 150, 1500) == 150 * mb);
	assert(webtrim_step(webtrim_trim_now(0, 0, 0), 0, WEBTRIM_GAME_MB, 700 * mb, 300, 0) == -1);
	// hidden at some point, then shown again: the player asked for the menus, so no game trim
	{
		int seen = webtrim_seen_hidden(0, 1, 0, 0); // starts with the dashboard shown
		assert(!seen && webtrim_trim_now(0, 1500, seen));
		seen = webtrim_seen_hidden(seen, 1, 1, 1); // hidden while the game runs
		assert(seen && webtrim_trim_now(1, 1500, seen));
		seen = webtrim_seen_hidden(seen, 1, 1, 0); // shown again
		assert(seen && !webtrim_trim_now(0, 1500, seen));
		assert(webtrim_step(webtrim_trim_now(0, 1500, seen), 0, 700, 700 * mb, 150, 1500) == -1);
		seen = webtrim_seen_hidden(seen, 0, 1, 0); // the game ends
		assert(!seen);
		seen = webtrim_seen_hidden(seen, 1, 0, 0); // the next game starts shown, and trims again
		assert(!seen && webtrim_trim_now(0, 1500, seen));
		seen = webtrim_seen_hidden(0, 1, 0, 1); // a game that starts with the dashboard already hidden
		assert(seen && !webtrim_trim_now(0, 1500, seen));
	}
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
	assert(!low_ends(&GUARD_LIMITS[0], 2, 2, 5700, 45) && !low_ends(&GUARD_LIMITS[0], 5, 2, 5700, 45));
	assert(low_ends(&GUARD_LIMITS[0], 2, 2, 5700, LOW_FAULTS) && low_ends(&GUARD_LIMITS[0], 2, 2, LOW_SWAP_MB - 1, 0) && low_ends(&GUARD_LIMITS[0], LOW_LONG_S, 2, 5700, 0));
	assert(!low_ends(&GUARD_LIMITS[0], 1.5, 2, 0, 9999));
	// Pistol Whip on 2026-12-27, as the guard saw it each 10 s until the watchdog: ended within 20 s of the first of these, not after 60
	static const struct { long mb; double faults; } whip[] = {{329, 426}, {311, 1138}, {283, 1058}, {267, 2079}, {271, 2013}, {251, 3608}};
	double held = 0, ended = 0;
	for (double t = 100; t < 160 && !ended; t += 0.5) {
		const int k = (int)((t - 100) / 10);
		held = mire_held(&GUARD_LIMITS[0], held, 0.5, whip[k].mb, whip[k].faults);
		ended = held >= MIRE_S ? t : 0;
	}
	assert(ended == 124.5);
	// what works stays: Steam as it starts, YouTube over a stream, a game's burst as a level loads
	assert(!mire_held(&GUARD_LIMITS[0], 14, 0.5, 1500, 5000) && !mire_held(&GUARD_LIMITS[0], 1, 0.5, 300, 700) && !mire_held(&GUARD_LIMITS[0], 1, 0.5, 191, 450));
	assert(mire_held(&GUARD_LIMITS[0], 9, 0.5, 300, 1500) == 9.5 && mire_held(&GUARD_LIMITS[0], 9.5, 0.5, 300, 900) == 8.5);
	// a game that needs nearly all there is: from too little until no game runs, not back and forth
	assert(!short_step(0, 1500, WEBTRIM_SHORT_MB) && short_step(0, 1500, WEBTRIM_SHORT_MB - 1) && short_step(1, 1500, 900));
	assert(!short_step(1, 0, 100) && !short_step(0, 0, 100)); // never without a game: a stream, the browser
	// from one game to the next: the end waits, and is stopped by a game that starts, whose settings are put again
	assert(short_next(0, 1, 1, SHORT_IDLE, 0, 0) == SHORT_ON && short_next(1, 1, 1, SHORT_IDLE, 0, 0) == SHORT_NOTHING);
	assert(short_next(1, 0, 0, SHORT_IDLE, 0, 4) == SHORT_NOTHING && short_next(1, 0, 0, SHORT_IDLE, 0, SHORT_END_AFTER_S) == SHORT_OFF);
	assert(short_next(1, 0, 0, SHORT_ENDS, 0, 30) == SHORT_NOTHING && short_next(1, 1, 1, SHORT_ENDS, 0, 0) == SHORT_STOP);
	assert(short_next(1, 1, 1, SHORT_ENDS, 1, 0) == SHORT_STOP && short_next(1, 1, 1, SHORT_IDLE, 1, 0) == SHORT_ON); // (told again until it is gone)
	assert(short_next(0, 1, 1, SHORT_BEGINS, 0, 0) == SHORT_NOTHING && short_next(0, 0, 0, SHORT_IDLE, 0, 99) == SHORT_NOTHING);
	// Pistol Whip as it loaded, then ran at 72: each of these ended it by the limits that hold otherwise
	const struct guard_limits *const game = &GUARD_LIMITS[1];
	static const struct { long mb; double faults; } loads[] = {{224, 3122}, {244, 3060}, {201, 2324}, {204, 2250}, {161, 2300}, {311, 1713}};
	held = 0;
	for (double t = 100; t < 160; t += 0.5) {
		const int k = (int)((t - 100) / 10);
		held = mire_held(game, held, 0.5, loads[k].mb, loads[k].faults);
		assert(!held && !(loads[k].mb < game->thrash_mb && loads[k].faults >= game->thrash_faults));
	}
	assert(mire_held(&GUARD_LIMITS[0], 0, 0.5, loads[0].mb, loads[0].faults) == 0.5);
	// and one that gets nowhere still ends: 6272 to 8395 a second for minutes, no picture
	assert(mire_held(game, 0, 0.5, 301, 6272) == 0.5 && mire_held(game, game->mire_s - 0.5, 0.5, 297, 8395) == game->mire_s);
	// Eleven Table Tennis on 2026-12-28, whose bursts pause: 3 s of each 20 under the limit (it never ended, and the headset stood still)
	held = ended = 0;
	for (double t = 0; t < 116 && !ended; t += 0.5) {
		held = mire_held(game, held, 0.5, 175, (int)t % 20 < 3 ? 3000 : 6500);
		ended = held >= game->mire_s ? t : 0;
	}
	assert(ended > 80 && ended < 110);
	assert(low_ends(game, 2, 2, LOW_SWAP_MB - 1, 0) && !low_ends(game, 2, 2, 5700, 3000));
	// Space Slurpies the same night, started after another game: 31 to 49 MB available for 12 s, 6.4 GB of swap free, 72 pictures a second
	assert(!low_ends(game, 12, 2, 6500, 369) && !low_ends(game, 40, 2, 6500, 369) && low_ends(game, LOW_LONG_SHORT_S, 2, 6500, 0));
	puts("ok");
	return 0;
}
