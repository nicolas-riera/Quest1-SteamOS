// web_away.h: the system button while the menus are not there. q1-memguard ends Steam's and SteamVR's web UIs for a game that needs nearly all of the
// memory (WEBAWAY_FILE, src/memguard/q1_webtrim.h), and SteamVR then does nothing at a press (2026-12-27). A press leaves a file: q1-memguard lets them start
// again, and vrwebhelper.sh opens the dashboard once they are there (device/holo-steamvr.sh).
#pragma once
#include <fcntl.h>
#include <unistd.h>

namespace q1away {

constexpr const char *kAway = "/run/quest1-web-away", *kAsked = "/run/user/1000/quest1-dashboard-asked";

struct Button
{
	bool down = false;
	//! At each update. true: it was asked for now
	bool Update(bool pressed, const char *away = kAway, const char *asked = kAsked)
	{
		const bool began = pressed && !down;
		down = pressed;
		if (!began || access(away, F_OK))
			return false;
		const int fd = open(asked, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		if (fd >= 0)
			close(fd);
		return fd >= 0;
	}
};

} // namespace q1away
