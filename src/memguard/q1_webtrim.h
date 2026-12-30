// q1_webtrim.h: Steam's and SteamVR's web UIs compressed into zram while nobody sees them, and while a game wants
// the memory and the dashboard has stayed shown since that game started (included by q1_memguard.c).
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
// what is left, and loads for a minute or two: the web UIs make room at once and up to that much, instead of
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
// 240 and 110 since 2026-12-27: held to 150 each second, Steam's hidden pages read their own program back from storage, 40 MB a second for as long as the
// game ran (libcef.so, 40 % of all that was read while Pistol Whip loaded).
static const struct webtrim_unit WEBTRIM_UNITS[] = {
	{"steam.service", "webui", "steamwebhelper", {NULL}, 300, 240, 0, 0, 0, 8192},
	// Steam Link VR's client: it receives and decodes the picture on screen, none of its memory is cold. It ran in
	// "main", without protection, and read 20-120 pages a second back from zram during a stream (2026-12-22).
	{"steam.service", "stream", "vrlink", {NULL}, 0, 0, 200, 200, 0, 8192},
	// vrserver starts the dashboard again when its web UI ended: until 2026-12-27 that one was never trimmed
	{"quest1-frame-dashboard.service", "webui", "vrwebhelper", {"quest1-apps.service", "quest1-steamvr.service"}, 200, 110, 300, 0, 64, 0},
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

//! Whether the dashboard has been hidden since this game started. Reset as the game starts, and when it ends.
//! 2026-12-27: shown since the start is a flat game that never closed the dashboard. Hidden and then shown again
//! is the player asking for the menus, and those are left alone.
static inline int webtrim_seen_hidden(int seen, int game, int was_game, int hidden)
{
	if (!game)
		return 0;
	if (!was_game)
		return hidden;
	return seen || hidden;
}

//! Whether the web UIs may be trimmed now. Hidden, the usual rule. While a game wants memory, also while the
//! dashboard has stayed shown since that game started: 2026-12-27, Reckless Gravity left the dashboard shown, the
//! start step ended in 3 s, and the menus read their pages back while the game's own buffer was still growing.
//! Once the dashboard has been hidden and shown again, the player asked for the menus, and the game trim stops.
static inline int webtrim_trim_now(int hidden, long wanted_mb, int seen_hidden)
{
	return hidden || (wanted_mb > 0 && !seen_hidden);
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
// Under what little a game that is loaded lives with: with 220 and 320 Pistol Whip, loaded, was held to 300 MB while 330 were available, and read the same
// pages back all the time (2026-12-27).
#define GAMEBRAKE_BELOW_MB 110
#define GAMEBRAKE_UNTIL_MB 170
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

// A game that needs nearly all there is (2026-12-27, Pistol Whip beside Steam: 1.2 GB of GPU memory and 1.5 GB of its own). While it runs and less than
// this is available, WEBTRIM_SHORT changes three things of the kernel's, and puts them back after it (device/holo-perf.sh): what is coldest goes to storage
// before zram, which held 780 MB of the memory itself; the reserve that is kept free goes from 160 to 70 MB; and a page of a program read back brings 3
// others along instead of 31. Any two of them were not enough.
#define WEBTRIM_SHORT "/usr/local/sbin/quest1-gameswap"
#define WEBTRIM_SHORT_STATE "/run/quest1-gameswap" //!< there while it is so
#define WEBTRIM_SHORT_MB 300

//! Whether it is to be so: from the moment that a game has too little until no game runs.
static inline int short_step(int is_short, long wanted_mb, long avail_mb)
{
	return wanted_mb > 0 && (is_short || avail_mb < WEBTRIM_SHORT_MB);
}

// Its end reads up to 1 GB back from storage. Somebody who goes from one game to the next starts the second within seconds, and that one loaded while the
// first one's pages came back into the memory it wanted, under the everyday limits as soon as they had: Gorilla Tag, started 4 s after another game, was
// ended 115 s later, and starts alone with 340 MB to spare (2026-12-29). So the end waits, and a game that starts meanwhile stops it.
#define SHORT_END_AFTER_S 20
enum short_run { SHORT_IDLE, SHORT_BEGINS, SHORT_ENDS }; //!< what WEBTRIM_SHORT is doing
enum short_do { SHORT_NOTHING, SHORT_ON, SHORT_OFF, SHORT_STOP };

//! What to do now. to_short: short_step's; a_game: one runs; cut: an end was stopped half way; no_game_s: for how long none has run
static inline enum short_do short_next(int is_short, int to_short, int a_game, enum short_run run, int cut, double no_game_s)
{
	if (run != SHORT_IDLE)
		return run == SHORT_ENDS && a_game ? SHORT_STOP : SHORT_NOTHING;
	if (to_short)
		return !is_short || cut ? SHORT_ON : SHORT_NOTHING;
	return is_short && no_game_s >= SHORT_END_AFTER_S ? SHORT_OFF : SHORT_NOTHING;
}

// What is a danger, by itself and in a game's short time. There, 2000 to 3100 reads a second from storage are how a game gets loaded: a quarter of the
// size each, and with what is cold on storage. Pistol Whip did that for 40 s with 160 to 250 MB available, then ran at 72 pictures a second.
struct guard_limits {
	long low_faults;    //!< storage faults a second under LOW_MB
	long thrash_mb, thrash_faults; //!< for THRASH_S
	long mire_faults;   //!< under MIRE_MB
	double mire_s;
	double low_long_s; //!< under LOW_MB with nothing else that says danger
};
#define LOW_SWAP_MB 512
#define LOW_FAULTS 400 // (a game that loads reads 100 to 200 a second of its own files)
#define LOW_LONG_S 12
// In a game's short time the kernel keeps 70 MB free instead of 160, so a game that loads stays under LOW_MB while its cold pages go to storage: Space
// Slurpies, started after another game (2026-12-28), was ended after 12 s of that, with 6.4 GB of swap free, 14 to 369 storage faults a second and 72
// pictures a second.
#define LOW_LONG_SHORT_S 45
#ifndef THRASH_MB
#define THRASH_MB 200
#endif
#ifndef THRASH_FAULTS
#define THRASH_FAULTS 700
#endif
#define MIRE_MB 400
#define MIRE_FAULTS 1000
#define MIRE_S 15
static const struct guard_limits GUARD_LIMITS[2] = {
	{LOW_FAULTS, THRASH_MB, THRASH_FAULTS, MIRE_FAULTS, MIRE_S, LOW_LONG_S},
	{4000, 120, 4500, 4500, 60, LOW_LONG_SHORT_S},
};

// Little memory available is a danger with nowhere to put more (the swap is full), with programs read back from storage, or when it lasts.
//! Whether MemAvailable under LOW_MB for low_s seconds ends the biggest app; after LOW_S at the earliest.
static inline int low_ends(const struct guard_limits *l, double low_s, double low_min_s, long swap_free_mb, double storage_faults_s)
{
	return low_s >= low_min_s && (swap_free_mb < LOW_SWAP_MB || storage_faults_s >= l->low_faults || low_s >= l->low_long_s);
}

// A game that holds more than there is: MemAvailable stays at 250 to 330 MB, which looks like enough, and what gives way is the programs' own code, read
// back from storage all the time. 2026-12-27, Pistol Whip, 50 s after its start: 1138 storage faults a second, then 1058, 2079, 2013 and 3608 in the next
// 40 s, no new picture in 25 s, threads in wait for a page for more than 5 s, and the headset started again by its watchdog (the kernel's fault, gone
// since: kernel/kernfs-notify-atomic.patch). Nothing else that works does that: Steam's own start gives 500 to 700 with 1.5 GB available, YouTube over a
// stream 450.
// It need not be so at every look: Eleven Table Tennis had 170 to 185 MB and 5000 to 12000 faults a second for 115 s (2026-12-28), and three seconds with
// fewer, now and then, began the 60 over each time, until the headset stood still. A pause now takes off twice its length, and memory that is back all of it.
//! For how long it has been so, in s. held: what this gave the time before, dt: the time since. From mire_s on the biggest app is ended.
static inline double mire_held(const struct guard_limits *l, double held, double dt, long avail_mb, double storage_faults_s)
{
	if (avail_mb >= MIRE_MB)
		return 0;
	if (storage_faults_s >= l->mire_faults)
		return held + dt;
	return held > 2 * dt ? held - 2 * dt : 0;
}

#endif
