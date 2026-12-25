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

struct webtrim_unit {
	const char *unit;  //!< its cgroup under WEBTRIM_SLICE
	const char *group; //!< the subgroup its processes go to
	const char *exe;   //!< their program (basename of /proc/PID/exe)
	const char *also;  //!< another unit's cgroup they can start in, or NULL
	long keep_mb;      //!< what the subgroup keeps in memory when it is trimmed (0: never trimmed)
	long low_mb;       //!< the subgroup's memory.low while the dashboard is shown
	long hidden_low_mb; //!< and while it is hidden
	long main_low_mb;  //!< the memory.low of the unit's "main" subgroup
	long unit_low_mb;  //!< and of the unit itself, 0: its MemoryLow= is left as it is
};

// Enough for what a hidden UI still touches (its timers, a notification).
static const struct webtrim_unit WEBTRIM_UNITS[] = {
	{"steam.service", "webui", "steamwebhelper", NULL, 300, 0, 0, 0, 8192},
	// Steam Link VR's client: it receives and decodes the picture on screen, none of its memory is cold. It ran in
	// "main", without protection, and read 20-120 pages a second back from zram during a stream (2026-12-22).
	{"steam.service", "stream", "vrlink", NULL, 0, 200, 200, 0, 8192},
	// A Quest game's engine (src/encore). It ran in "main" without protection, among the first to go to swap: worn, 14000 to 31000 of its pages
	// a minute read back, and the starts of two songs stood still for 1.3 and 1.8 s, 7663 and 2078 pages waited for (2026-12-25).
	// memory.low locks nothing: it only has the kernel take from others first. 900 MB, for the 740 to 790 MB that game had of its own by its
	// engine's count: with the 1744 MB that SteamVR, the dashboard, Monado, the tracking and the sound have (device/holo-perf.sh), 1166 MB of
	// the 3810 stay for the kernel, the GPU and Steam. Over it a cgroup is not protected at all on this kernel, so a game that
	// takes more, or whose files' cache grows, is reclaimed as any other; and webtrim_game_low() lets go of it when all is short.
	{"steam.service", "game", "encore-engine", "quest1-apps.service", 0, 900, 900, 0, 8192},
	{"quest1-frame-dashboard.service", "webui", "vrwebhelper", "quest1-apps.service", 200, 300, 0, 64, 0},
};

// Under GIVE MB available the game's protection goes, until there are BACK MB again: were everything protected, the kernel would take from all
// alike, the tracking and Monado too (4.4's may_thrash).
#define WEBTRIM_GAME_GIVE_MB 120
#define WEBTRIM_GAME_BACK_MB 200

//! The memory.low of a game's subgroup (MB) that would have low_mb, and has had_mb now.
static inline long webtrim_game_low(long low_mb, long had_mb, long avail_mb)
{
	return avail_mb < (had_mb > 0 ? WEBTRIM_GAME_GIVE_MB : WEBTRIM_GAME_BACK_MB) ? 0 : low_mb;
}

//! Whether the program at path (a /proc/PID/exe link's target) is the web UI's: its file name, so that Steam's
//! install folder does not matter. A deleted program (" (deleted)" after an update) still counts.
static inline int webtrim_is_web(const char *path, const char *exe)
{
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	const size_t n = strlen(exe);
	return !strncmp(base, exe, n) && (base[n] == 0 || !strcmp(base + n, " (deleted)"));
}

//! The memory.high (bytes) of the next step, which reclaims down to it, or -1 for none: the dashboard shown or hidden
//! for too short a time, enough memory available, or a web UI already down to what it keeps. wanted_mb: what a game asked
//! for, 0 without one.
static inline long long webtrim_step(int hidden, double hidden_for_s, long avail_mb, long long used, long keep_mb,
				     long wanted_mb)
{
	const long long keep = (long long)keep_mb << 20, step = (long long)WEBTRIM_STEP_MB << 20;
	const long wanted = wanted_mb > WEBTRIM_WANTED_MAX_MB ? WEBTRIM_WANTED_MAX_MB : wanted_mb;
	const long below = wanted > WEBTRIM_BELOW_MB ? wanted : WEBTRIM_BELOW_MB;
	if (!keep || !hidden || hidden_for_s < (wanted > 0 ? 0 : WEBTRIM_AFTER_S) || avail_mb >= below || used <= keep)
		return -1;
	return used - step > keep ? used - step : keep;
}

#endif
