// SPDX-License-Identifier: MIT
// q1_menuhold.h: Steam's and SteamVR's web UIs stand still (SIGSTOP) while a PC game runs and the dashboard is hidden. Nobody sees them then, but they
// draw, read and answer each other: with both of them stopped the headset's CPUs do 60 to 150 % of a core less, and what is compressed of their memory
// stays so, so they can be squeezed to MENUHOLD_KEEP_MB instead of what they work with.
//
// q1-memguard stops them (it knows the game and has their processes in two cgroups, q1_webtrim.h). A stopped web UI does not open the dashboard, so
// whoever asks for it wakes them first: the SteamVR driver at the menu button's press, vrdash, and q1-memguard itself as the dashboard shows or the game ends.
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
static inline int menuhold_wanted(int steam_game, int hidden, int woken, double quiet_s, int held)
{
	if (!steam_game || !hidden || woken)
		return 0;
	return held || quiet_s >= MENUHOLD_AFTER_S;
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
