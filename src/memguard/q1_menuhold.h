// SPDX-License-Identifier: MIT
// q1_menuhold.h: Steam's and SteamVR's web UIs stand still (SIGSTOP) while a game runs, a PC game of Steam's or a Quest game of Encore's, and the
// dashboard is hidden. Nobody sees them then, but they draw, read and answer each other: with both of them stopped the headset's CPUs do 60 to 150 % of
// a core less, and what is compressed of their memory stays so, so they can be squeezed to MENUHOLD_KEEP_MB instead of what they work with.
//
// q1-memguard stops them (it knows the game and has their processes in two cgroups, q1_webtrim.h). A stopped web UI does not open the dashboard, so
// whoever asks for it wakes them first: the SteamVR driver at the menu button's press and at a game's request for the keyboard, each program that calls
// ShowDashboard, the `steam` command that hands over a link (the power button's too), and q1-memguard itself as the dashboard shows or the game ends.
// The whole list, with a test for each: docs/performance.md. Whatever else needs one of their pages goes in there.
#ifndef Q1_MENUHOLD_H
#define Q1_MENUHOLD_H

#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MENUHOLD_WAKE "/run/user/1000/quest1-menus-wake" //!< made by who woke them, taken away by q1-memguard
#define MENUHOLD_AFTER_S 15 // hidden and left alone for this long first
#define MENUHOLD_KEEP_MB 20 // with 8 the first menu came no later either, but what has to come back is read from zram one page at a time

//! Whether they are to stand still from now on. quiet_s: for how long the dashboard has been hidden and nobody has woken them.
static inline int menuhold_wanted(int a_game, int hidden, int woken, double quiet_s, int held)
{
	if (!a_game || !hidden || woken)
		return 0;
	return held || quiet_s >= MENUHOLD_AFTER_S;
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

//! Sends sig to each process of the two cgroups; returns how many there were.
static inline int menuhold_signal(int sig)
{
	static const char *const procs[] = {"/sys/fs/cgroup/system.slice/steam.service/webui/cgroup.procs",
					    "/sys/fs/cgroup/system.slice/quest1-frame-dashboard.service/webui/cgroup.procs"};
	int n = 0;
	for (unsigned i = 0; i < sizeof(procs) / sizeof(*procs); i++) {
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

//! For who is about to ask for the dashboard. The mark goes first, so that q1-memguard does not stop them again in between.
static inline void menuhold_wake(void)
{
	const int fd = open(MENUHOLD_WAKE, O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0644);
	if (fd >= 0)
		close(fd);
	menuhold_signal(SIGCONT);
}

#endif
