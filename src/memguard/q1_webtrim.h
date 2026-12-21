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
// hidden this long first, so that a dashboard closed and opened again at once is not trimmed in between
#define WEBTRIM_AFTER_S 10
// while the usage stays over the limit, the limit is written again (that write is what reclaims) this often
#define WEBTRIM_AGAIN_S 5

struct webtrim_unit {
	const char *unit; //!< its cgroup under WEBTRIM_SLICE
	const char *exe;  //!< the web UI's program (basename of /proc/PID/exe)
	long high_mb;     //!< memory.high of its webui cgroup while the dashboard is hidden
};

// High enough to hold what a hidden UI still touches (its timers, a notification): the kernel reclaims past the
// limit in batches and settled at 240 MB for Steam's web processes with a 450 MB limit (2026-12-21).
static const struct webtrim_unit WEBTRIM_UNITS[] = {
	{"steam.service", "steamwebhelper", 300},
	{"quest1-frame-dashboard.service", "vrwebhelper", 200},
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

//! The memory.high value to write: the limit once the dashboard has been hidden WEBTRIM_AFTER_S seconds, else none.
static inline long long webtrim_high(int hidden, double hidden_for_s, long high_mb)
{
	return hidden && hidden_for_s >= WEBTRIM_AFTER_S ? (long long)high_mb << 20 : -1;
}

#endif
