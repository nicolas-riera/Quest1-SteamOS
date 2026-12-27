// q1_webtrim.h: Steam's and SteamVR's web UIs compressed into zram while nobody sees them (included by q1_memguard.c).
//
// 2026-12-21: with Steam, SteamVR and the dashboard idle, Steam's web processes (steamwebhelper) held ~700 MB and
// SteamVR's (vrwebhelper) ~290-410 MB, the most of any part of the headset, and what a standalone game (FEX, Lepton)
// will need. While the dashboard is hidden nobody sees them, yet the kernel only reclaims them once memory runs out,
// together with everything else (the tracking's, Monado's and the game's own pages). A cgroup v2 memory.high on those
// processes alone makes the kernel reclaim theirs first: measured with the dashboard hidden, Steam's cgroup 841 ->
// 314 MB and MemAvailable 699 -> 1077 MB, zram holding 445 MB in 108 MB; the dashboard opened again, the quick
// settings popup came in 340-590 ms (560-1070 ms before), with 91 MB read back from zram meanwhile, and 277 MB more
// available than before after six clicks (docs/performance.md, "Steam's web UI in zram while the dashboard is hidden").
//
// 2026-12-22: that limit, set 10 s after each hiding, made a stream stutter as it started (user, worn). The dashboard
// hides by itself then, and SteamVR's web UI draws the stream's buttons: 330 MB were compressed at up to 68 MB/s and
// read back at 23 MB/s a few seconds later, CPUs 4-7 at 97-99 %; and the write that reclaims went on for seconds
// after the dashboard was shown again, against the UI that read its pages back. So now it is done only when memory is
// short (WEBTRIM_BELOW_MB, less than a stream leaves), after a longer time hidden, one small step at a time, and no
// limit stays behind: a step under way when the dashboard is shown is the last one.
//
// The same day: the subgroups had also lost the dashboard's protection. Its unit has MemoryLow=400M, but on this 4.4
// kernel a cgroup is protected only if it and all its ancestors are under their own memory.low, and "main" and "webui"
// had 0: SteamVR's UI went to swap among the first. And vrwebhelper is started by whichever OpenVR client comes first:
// q1apps, half of the time, in whose cgroup it then stayed. So the subgroups have a memory.low of their own (the web UI's
// only while the dashboard is shown: hidden, it is what goes first), and vrwebhelper is looked for in
// quest1-apps.service too. Steam's web UI has none, as before: with 450 MB kept for it and little memory left, all
// the rest went to swap and back at 80 MB/s each way and the headset hardly answered for a minute.
//
// steam.service and quest1-frame-dashboard.service delegate their cgroup with their processes in a "main" subgroup
// (Delegate=, DelegateSubgroup=main; their ExecStartPre/Post commands in ".control", where vrwebhelper starts, from the
// dashboard unit's `vrdash show`); the games Steam starts stay there, never limited. The web processes go to a
// "webui" subgroup of their own: memory is charged to the cgroup of the process that touches it first, so they move
// as soon as they appear (each second), and the renderers they fork later are born there. The dashboard's state comes
// from the SteamVR driver (driver_quest1.cpp): a flag file that exists while the dashboard is hidden.
#ifndef Q1_WEBTRIM_H
#define Q1_WEBTRIM_H

#include <stdlib.h>
#include <string.h>

#define WEBTRIM_FLAG "/run/user/1000/quest1-dashboard-hidden"
#define WEBTRIM_SLICE "/sys/fs/cgroup/system.slice/"
// hidden this long first: a dashboard closed and opened again, or a stream that starts, is not trimmed in between
#define WEBTRIM_AFTER_S 30
// only while MemAvailable is under this (an everyday stream leaves 350-700 MB)
#define WEBTRIM_BELOW_MB 300
// what one step reclaims, one step a second at most
#define WEBTRIM_STEP_MB 32
// A Quest game (src/encore) says here how many MB it wants available, while it runs: 2026-12-24, issue #168. It starts with
// what is left, and loads for a minute or two: the web UIs nobody sees make room at once and up to that much, instead of
// when it is nearly too late. The file is /run's, gone at each start of the headset; encore-run takes it away after the game.
#define WEBTRIM_WANTED "/run/user/1000/encore-wants-mb"
#define WEBTRIM_WANTED_MAX_MB 1500
// Whose wish that is: the process that runs the game. Killed with Steam, it leaves both files, and until the next game the web UIs were pressed into
// zram as if one ran (2026-12-27).
#define WEBTRIM_GAME_PID "/run/user/1000/encore-game"
// The same for a game that Steam starts, which writes no such file
#define WEBTRIM_GAME_MB 1500
// A game loads faster than steps of 32 MB: for one, a step is all that is missing, reclaimed by this many writers side by side
#define WEBTRIM_GAME_WRITERS 3

// 2026-12-27: as a game starts, the file cache goes too (drop_caches, 0.3 s). Each unit or ssh session that ended leaves a memory cgroup behind for as long
// as pages are charged to it: 594 after 4 h of work on the headset. What the kernel takes from a cgroup at first is a 4096th of each of its lists, which
// is nothing for a list under 16 MB: so 530 MB of files that nobody reads stayed, counted as available, and all that was needed came from the one
// large cgroup, the game's. Pistol Whip read 10,000 to 18,000 pages a second back from zram while it loaded with 520 MB "available"; 300 to 4,000 without them.
#define WEBTRIM_DROP "/proc/sys/vm/drop_caches"

// 2026-12-27: a game that needs nearly all of the memory. Pistol Whip takes 1.4 GB of textures, which are the GPU's and are never swapped, and 1.3 GB of its
// own, and was ended 45 to 80 s after its start. The web UIs that nobody sees still held some 550 MB, trimmed: textures of hidden pages, their code, their pages in
// zram. With their processes ended it shows 71.8 pictures a second, with 300 MB available. So before a game is ended for want of memory, they are. Their starters
// (memtrim.c for Steam's, vrwebhelper.sh for SteamVR's) wait while this file is there; it goes with the game, or as the dashboard is opened, and they are back
// some seconds later.
#define WEBAWAY_FILE "/run/quest1-web-away"
// The menu's button was pressed meanwhile (src/steamvr-quest1/web_away.h): SteamVR does nothing without them. They start again, and stay this long at least
#define WEBAWAY_ASKED "/run/user/1000/quest1-dashboard-asked"
#define WEBAWAY_KEPT_S 60
// Sooner than a game would be ended (THRASH_FAULTS): what a game reads back meanwhile is a stutter
#define WEBAWAY_FAULTS 100
// With less than this it does not wait: a game takes 70 MB a second as it loads (Pistol Whip was at 26 MB after the 3 s, before this line)
#define WEBAWAY_NOW_MB 100
// A game whose own memory has been pressed into zram for this long in all (gamebrake_high) does not fit: Pistol Whip loaded at a crawl for 36 s with 140 to
// 200 MB available, and few pages came from storage
#define WEBAWAY_BRAKED_S 8
#define WEBAWAY_COOLDOWN_S 6 // their memory takes a moment to come back

//! Whether the web UIs are ended now. short_s: how long MemAvailable has been under THRASH_MB; braked_s: see WEBAWAY_BRAKED_S; ends: whether a program is
//! about to be ended.
static inline int webaway_ends(int gaming, int hidden, int away, long avail_mb, double short_s, double storage_faults_s, int braked_s, int ends)
{
	return gaming && hidden && !away &&
	       (ends || avail_mb < WEBAWAY_NOW_MB || braked_s >= WEBAWAY_BRAKED_S || (short_s >= 3 && storage_faults_s >= WEBAWAY_FAULTS));
}

struct webtrim_unit {
	const char *unit;  //!< its cgroup under WEBTRIM_SLICE
	const char *group; //!< the subgroup its processes go to
	const char *exe;   //!< their program (basename of /proc/PID/exe)
	const char *also[2]; //!< other units' cgroups they can start in
	long keep_mb;      //!< what the subgroup keeps in memory when it is trimmed (0: never trimmed)
	long game_keep_mb; //!< and while a game runs
	long low_mb;       //!< the subgroup's memory.low while the dashboard is shown
	long hidden_low_mb; //!< and while it is hidden
	long main_low_mb;  //!< the memory.low of the unit's "main" subgroup
	long unit_low_mb;  //!< and of the unit itself, 0: its MemoryLow= is left as it is
};

// Enough for what a hidden UI still touches (its timers, a notification).
// Less while a game runs (2026-12-25): 150 and 60 MB instead of 300 and 200 left QuakeQuest 553-591 MB at its first frame instead of
// 370-446, and the first menu opened after it came 0.2 s later (docs/performance.md).
static const struct webtrim_unit WEBTRIM_UNITS[] = {
	{"steam.service", "webui", "steamwebhelper", {NULL}, 300, 150, 0, 0, 0, 8192},
	// Steam Link VR's client: it receives and decodes the picture on screen, none of its memory is cold. It ran in
	// "main", without protection, and read 20-120 pages a second back from zram during a stream (2026-12-22).
	{"steam.service", "stream", "vrlink", {NULL}, 0, 0, 200, 200, 0, 8192},
	// vrserver starts the dashboard again when its web UI ended: until 2026-12-27 that one was never trimmed
	{"quest1-frame-dashboard.service", "webui", "vrwebhelper", {"quest1-apps.service", "quest1-steamvr.service"}, 200, 60, 300, 0, 64, 0},
};

//! Whether the program at path (a /proc/PID/exe link's target) is the web UI's: its file name, so that Steam's
//! install folder does not matter. A deleted program (" (deleted)" after an update) still counts.
static inline int webtrim_is_web(const char *path, const char *exe)
{
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	const size_t n = strlen(exe);
	return !strncmp(base, exe, n) && (base[n] == 0 || !strcmp(base + n, " (deleted)"));
}

//! What a game wants, in MB, from the two files (NULL: not there); alive: whether the process in the second is.
static inline long webtrim_wanted(const char *asked, const char *pid, int (*alive)(long))
{
	const long mb = asked ? atol(asked) : 0, p = pid ? atol(pid) : 0;
	return mb > 0 && (p <= 0 || alive(p)) ? mb : 0;
}

//! Whether a process is a game of Steam's, from its arguments (/proc/PID/cmdline, each ends with a 0): Steam runs what it starts
//! under "SteamLaunch AppId=N". SteamVR (250820), Steam Link (353370, 353380) and a stream are none, nor is Encore's window, a shortcut.
static inline int webtrim_is_game(const char *cmd, size_t n)
{
	int launch = 0, game = 0;
	for (const char *a = cmd; a < cmd + n; a += strlen(a) + 1) {
		if (!strcmp(a, "SteamLaunch"))
			launch = 1;
		else if (!strncmp(a, "AppId=", 6))
			game = atoll(a + 6) > 0 && strcmp(a + 6, "250820") && strcmp(a + 6, "353370") && strcmp(a + 6, "353380");
		else if (webtrim_is_web(a, "encore") || webtrim_is_web(a, "vrlink"))
			return 0;
	}
	return launch && game;
}

//! The memory.high (bytes) of the next step, which reclaims down to it, or -1 for none: the dashboard shown or hidden
//! for too short a time, enough memory available, or a web UI already down to what it keeps. wanted_mb: what a game asked
//! for, 0 without one.
static inline long long webtrim_step(int hidden, double hidden_for_s, long avail_mb, long long used, long keep_mb,
				     long wanted_mb)
{
	const long wanted = wanted_mb > WEBTRIM_WANTED_MAX_MB ? WEBTRIM_WANTED_MAX_MB : wanted_mb;
	const long below = wanted > WEBTRIM_BELOW_MB ? wanted : WEBTRIM_BELOW_MB;
	const long step_mb = wanted > 0 && below - avail_mb > WEBTRIM_STEP_MB ? below - avail_mb : WEBTRIM_STEP_MB;
	const long long keep = (long long)keep_mb << 20, step = (long long)step_mb << 20;
	if (!keep || !hidden || hidden_for_s < (wanted > 0 ? 0 : WEBTRIM_AFTER_S) || avail_mb >= below || used <= keep)
		return -1;
	return used - step > keep ? used - step : keep;
}

// A game that takes memory faster than the kernel compresses what is cold: the web UIs have nothing left to give, and MemAvailable falls by 50 MB a
// second. 2026-12-26: Synth Riders and Pistol Whip were ended so while they loaded (49 and 65 MB available for 2 s), with 5.7 GB of swap free, a
// ratio of 5 in zram and 31 to 45 storage faults a second, which is no danger at all. The game makes room itself now: memory.high of the cgroup it is in
// (Steam's processes', "main") goes under what that holds, so its own cold pages are compressed and whatever takes more memory there does that work
// first. It goes away as soon as there is room. A game that has loaded does not notice: it takes no more.
#define GAMEBRAKE_BELOW_MB 220
#define GAMEBRAKE_UNTIL_MB 320
#define GAMEBRAKE_STEP_MB 64
#define GAMEBRAKE_KEEP_MB 300 // not under this. With 600 one start of Synth Riders in two was still ended, 535 MB held and 53 available

//! The memory.high (bytes) of the cgroup that a game is in, or -1 for none. braking: it has one now.
static inline long long gamebrake_high(int braking, long wanted_mb, long avail_mb, long long used)
{
	const long long keep = (long long)GAMEBRAKE_KEEP_MB << 20, high = used - ((long long)GAMEBRAKE_STEP_MB << 20);
	if (wanted_mb <= 0 || avail_mb >= (braking ? GAMEBRAKE_UNTIL_MB : GAMEBRAKE_BELOW_MB) || used <= keep)
		return -1;
	return high > keep ? high : keep;
}

// Little memory available is a danger with nowhere to put more (the swap is full), with programs read back from storage, or when it lasts.
#define LOW_SWAP_MB 512
#define LOW_FAULTS 400 // (a game that loads reads 100 to 200 a second of its own files)
#define LOW_LONG_S 12

//! Whether MemAvailable under LOW_MB for low_s seconds ends the biggest app; after LOW_S at the earliest.
static inline int low_ends(double low_s, double low_min_s, long swap_free_mb, double storage_faults_s)
{
	return low_s >= low_min_s && (swap_free_mb < LOW_SWAP_MB || storage_faults_s >= LOW_FAULTS || low_s >= LOW_LONG_S);
}

// A game that holds more than there is, held back by its brake (above): MemAvailable stays at 250 to 330 MB, which looks like enough, and what gives way
// is the programs' own code, read back from storage all the time. 2026-12-27, Pistol Whip, 50 s after its start: 1138 storage faults a second, then
// 1058, 2079, 2013 and 3608 in the next 40 s, no new picture in 25 s, threads in wait for a page for more than 5 s, and the headset started again by
// its watchdog. Nothing that works does that: Steam's own start gives 500 to 700 with 1.5 GB available, YouTube over a stream 450.
#define MIRE_MB 400
#define MIRE_FAULTS 1000
#define MIRE_S 15

//! Since when it is so, 0: it is not. t: now, since: what this gave the time before. From MIRE_S on the biggest app is ended.
static inline double mire_since(double since, double t, long avail_mb, double storage_faults_s)
{
	if (avail_mb >= MIRE_MB || storage_faults_s < MIRE_FAULTS)
		return 0;
	return since ? since : t;
}

#endif
