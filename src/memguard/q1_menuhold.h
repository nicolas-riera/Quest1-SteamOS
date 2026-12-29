// SPDX-License-Identifier: MIT
// q1_menuhold.h: Steam's and SteamVR's web UIs stand still (SIGSTOP) while a game loads, a PC game of Steam's or a Quest game of Encore's, and the
// dashboard is hidden. Nobody sees them then, but they draw, read and answer each other: with both of them stopped the headset's CPUs do 60 to 150 % of
// a core less, and what is compressed of their memory stays so, so they can be squeezed to MENUHOLD_KEEP_MB instead of what they work with.
//
// Only while it loads (2026-12-29). They stood still for as long as the game ran, and these pages are not only the dashboard: they draw Steam's
// notifications (a low battery's), the sign that somebody watches, the volume's bar, "Next up", the lenses' distance and the windows left floating in the
// game. One process draws all of a UI's windows, so none of them can stand still by itself. Once the game shows its pictures steadily they go on for good.
//
// q1-memguard stops them (it knows the game and has their processes in two cgroups, q1_webtrim.h). A stopped web UI does not open the dashboard, so
// whoever asks for it wakes them first: the SteamVR driver at the menu button's press and at a game's request for the keyboard, each program that calls
// ShowDashboard, the `steam` command that hands over a link (the power button's too), and q1-memguard itself as the dashboard shows or the game ends.
// The whole list, with a test for each: docs/performance.md. Whatever else needs one of their pages goes in there.
//
// SteamVR's page also draws panels over a game while the dashboard is hidden: "Next up" with the game's name until its first picture, and the lenses'
// distance as the slider moves. Stopped in between, "Next up" stayed over the whole of Pistol Whip, and the distance never showed (worn, 2026-12-29).
// Those need that page alone, for a moment, and Steam's (three times its memory) stays asleep: menuhold_wake_panel().
//
// A moment was 6 s, and with 150 to 340 MB available it was too short: Gorilla Tag's first picture woke a page of which 5 MB were left in memory, and it
// was stopped again before it had read the rest back, with "Next up" still there, until the menu was opened 35 s later (worn, 2026-12-29). So:
// - SteamVR's page is not stopped at all before the game's first picture (menuhold_pictured): it takes "Next up" away with what it needs in memory;
// - neither page is stopped while it still reads itself back (menuhold_busy), within a limit.
#ifndef Q1_MENUHOLD_H
#define Q1_MENUHOLD_H

#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MENUHOLD_WAKE "/run/user/1000/quest1-menus-wake" //!< made by who woke them, taken away by q1-memguard
#define MENUHOLD_WAKE_PANEL "/run/user/1000/quest1-panel-wake" //!< the same, for SteamVR's page alone and for MENUHOLD_PANEL_S
#define MENUHOLD_PANEL_S 6     // a panel is shown for 1 to 2 s and fades for 0.5 to 1 (systemui.js of 2.19.3), after its page is back in memory
#define MENUHOLD_PANEL_MOST_S 30   // ... and for so long at most, while it still reads itself back
#define MENUHOLD_BUSY_FAULTS 100   // major faults a second of a page's processes: it still does (zram's count, they are most of them)
#define MENUHOLD_BUSY_MOST_S 45    // woken, and never at rest: after so long that is no longer waited for
#define MENUHOLD_UNPICTURED_S 90   // a game that shows no picture (one on the desktop) has none to wait for
#define MENUHOLD_PICTURE_S 2   // a game's first picture after so long without one: "Next up" may be there
#define MENUHOLD_AFTER_S 15 // hidden and left alone for this long first
#define MENUHOLD_PLAYED "/run/user/1000/quest1-game-plays" //!< made by the layer in vrcompositor (menuhold_plays), taken away by q1-memguard
#define MENUHOLD_LOADING_S 120     // a game that never plays steadily, or not in VR, is over its loading by then
#define MENUHOLD_STEADY_S 5        // pictures for this long, ...
#define MENUHOLD_STEADY_GAP_MS 250 // ... none of them on show for longer than this: it plays
#define MENUHOLD_KEEP_MB 20 // with 8 the first menu came no later either, but what has to come back is read from zram one page at a time

//! Whether a game still loads: it has not played steadily yet, for game_s seconds
static inline int menuhold_loads(int played, double game_s)
{
	return !played && game_s < MENUHOLD_LOADING_S;
}

//! The layer's, at each new picture of a game: true once, as it has played steadily for MENUHOLD_STEADY_S
struct menuhold_steady
{
	unsigned long long from_ns, last_ns;
	int told;
};

static inline int menuhold_plays(struct menuhold_steady *s, unsigned long long now_ns)
{
	if (!s->last_ns || now_ns < s->last_ns || now_ns - s->last_ns > MENUHOLD_STEADY_GAP_MS * 1000000ull) {
		s->from_ns = now_ns;
		s->told = 0;
	}
	s->last_ns = now_ns;
	if (s->told || now_ns - s->from_ns < MENUHOLD_STEADY_S * 1000000000ull)
		return 0;
	return s->told = 1;
}

//! Whether they are to stand still from now on. quiet_s: for how long the dashboard has been hidden and nobody has woken them.
static inline int menuhold_wanted(int loads, int hidden, int woken, double quiet_s, int held)
{
	if (!loads || !hidden || woken)
		return 0;
	return held || quiet_s >= MENUHOLD_AFTER_S;
}

//! Whether SteamVR's page may stand still as far as "Next up" goes: the game has had a picture, or runs for so long without one
static inline int menuhold_pictured(int picture, double game_s)
{
	return picture || game_s >= MENUHOLD_UNPICTURED_S;
}

//! Whether a page still reads itself back, by its processes' major faults now and `s` seconds ago (fewer: one of them ended)
static inline int menuhold_busy(long long before, long long now, double s)
{
	return s > 0 && now > before && (double)(now - before) >= MENUHOLD_BUSY_FAULTS * s;
}

//! Whether SteamVR's page, awake for a panel since woken_s seconds and at least until `over`, is stopped again
static inline int menuhold_panel_ends(int over, double woken_s, int busy)
{
	return over && (!busy || woken_s >= MENUHOLD_PANEL_MOST_S);
}

//! The major faults of a process, field 12 of its /proc/PID/stat; its name, in brackets, may have any character
static inline long long menuhold_faults(const char *stat)
{
	const char *p = strrchr(stat, ')');
	for (int field = 2; p && field < 12; field++)
		p = strchr(p + 1, ' ');
	return p ? atoll(p + 1) : 0;
}

// While they stand still, the graphics memory of Steam's pages stays: nothing swaps it out. Most of it is the graphics process's, and its browser
// makes a new one when it goes on and finds it gone. So that one alone is ended where a game can use the room: 1551 MB available became 1723, and the
// menu after it came as fast as without (0.23 s, its first popup 1.8 s; 0.22 and 2.1 without; 2026-12-27). Once in the browser's
// life: Steam counts the starts of its graphics process itself, and at the third ("Triggering shutdown due to GPU process restarts" in
// steamwebhelper.log) it ends all of its pages, 10 s after the menu was wanted. So only the first one, which is as old as the browser, and one that
// came after it, by us or by a crash, never.
#define GPUDROP_BELOW_MB 600 // MemAvailable: it is there once, so for a game that needs it
#define GPUDROP_AFTER_S 20   // held for this long: a menu opened again right away finds it
#define GPUDROP_FIRST_S 30   // the first one starts within a second or two of the browser, the next only after a menu's pause

static inline int gpudrop_wanted(int held, double held_s, long avail_mb)
{
	return held && held_s >= GPUDROP_AFTER_S && avail_mb < GPUDROP_BELOW_MB;
}

//! Whether it is the browser's first, from the starts of both (field 22 of /proc/PID/stat, in ticks); 0: not known
static inline int gpudrop_is_first(long long browser, long long gpu, long ticks_a_second)
{
	return browser > 0 && gpu >= browser && gpu - browser < GPUDROP_FIRST_S * ticks_a_second;
}

//! The start of a process, from its /proc/PID/stat; its name, in brackets, may have any character
static inline long long gpudrop_start(const char *stat)
{
	const char *p = strrchr(stat, ')');
	for (int field = 2; p && field < 22; field++)
		p = strchr(p + 1, ' ');
	return p ? atoll(p + 1) : 0;
}

//! Whether a process is a browser's graphics process, from its arguments (/proc/PID/cmdline, each ends with a 0)
static inline int gpudrop_is_gpu(const char *cmd, size_t n)
{
	for (const char *a = cmd; a < cmd + n; a += strlen(a) + 1)
		if (!strcmp(a, "--type=gpu-process"))
			return 1;
	return 0;
}

//! Whether it is the browser itself: Chromium gives every other process of its a --type=
static inline int gpudrop_is_browser(const char *cmd, size_t n)
{
	for (const char *a = cmd; a < cmd + n; a += strlen(a) + 1)
		if (!strncmp(a, "--type=", 7))
			return 0;
	return n > 0;
}

enum menuhold_page { MENUHOLD_STEAM, MENUHOLD_STEAMVR, MENUHOLD_PAGES };

//! Sends sig to each process of the pages' cgroups from `first` to `last`; returns how many there were.
static inline int menuhold_signal_to(enum menuhold_page first, enum menuhold_page last, int sig)
{
	static const char *const procs[MENUHOLD_PAGES] = {"/sys/fs/cgroup/system.slice/steam.service/webui/cgroup.procs",
							  "/sys/fs/cgroup/system.slice/quest1-frame-dashboard.service/webui/cgroup.procs"};
	int n = 0;
	for (int i = first; i <= (int)last; i++) {
		char text[4096];
		const int fd = open(procs[i], O_RDONLY | O_CLOEXEC);
		const ssize_t got = fd >= 0 ? read(fd, text, sizeof(text) - 1) : -1;
		if (fd >= 0)
			close(fd);
		if (got <= 0)
			continue;
		text[got] = 0;
		// (a list cut off at the end: its last line is not a whole number)
		for (char *p = text, *e; (e = strchr(p, '\n')); p = e + 1) {
			const long pid = strtol(p, NULL, 10);
			if (pid > 1 && kill((pid_t)pid, sig) == 0)
				n++;
		}
	}
	return n;
}

//! ... of both
static inline int menuhold_signal(int sig)
{
	return menuhold_signal_to(MENUHOLD_STEAM, MENUHOLD_STEAMVR, sig);
}

//! For who is about to ask for the dashboard. The mark goes first, so that q1-memguard does not stop them again in between.
static inline void menuhold_wake(void)
{
	const int fd = open(MENUHOLD_WAKE, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
	if (fd >= 0)
		close(fd);
	menuhold_signal(SIGCONT);
}

//! For who knows that SteamVR has a panel to show or to take away over the game. q1-memguard does the rest, within a few milliseconds.
static inline void menuhold_wake_panel(void)
{
	const int fd = open(MENUHOLD_WAKE_PANEL, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
	if (fd >= 0)
		close(fd);
}

//! For the layer: the game plays
static inline void menuhold_mark_played(void)
{
	const int fd = open(MENUHOLD_PLAYED, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
	if (fd >= 0)
		close(fd);
}

//! Whether a game's picture is the first after so long without one that SteamVR may show who is next. before_ns: the last one's time, 0: none
static inline int menuhold_first_picture(unsigned long long before_ns, unsigned long long now_ns)
{
	return !before_ns || (now_ns > before_ns && now_ns - before_ns >= MENUHOLD_PICTURE_S * 1000000000ull);
}

#endif
