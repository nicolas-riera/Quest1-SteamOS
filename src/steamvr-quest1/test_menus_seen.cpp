// menus_seen.h: the menus' pages are awake for as long as the dashboard or a keyboard is wanted, and for no longer.
#include "menus_seen.h"
#include "../memguard/q1_menuhold.h"
#include <cstdio>

#define CHECK(c) \
	do { \
		if (!(c)) { \
			fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
			return 1; \
		} \
	} while (0)

int main()
{
	MenusSeen s;
	CHECK(s.Any()); // nothing known yet: nothing is stopped
	CHECK(!s.OnEvent(1201) && s.Any());
	CHECK(s.OnEvent(MenusSeen::DashboardDeactivated) && !s.Any());
	// a game asks for the keyboard with the dashboard closed, and the player types for minutes
	CHECK(s.OnEvent(MenusSeen::KeyboardOpened) && s.Any());
	CHECK(!menuhold_wanted(1, !s.Any(), 0, 600, 0) && !menuhold_wanted(1, !s.Any(), 0, 600, 1));
	CHECK(s.OnEvent(MenusSeen::KeyboardClosed) && !s.Any());
	CHECK(menuhold_wanted(1, !s.Any(), 0, MENUHOLD_AFTER_S, 0));
	// the dashboard comes and goes over an open keyboard, in either order
	s.OnEvent(MenusSeen::KeyboardOpened);
	s.OnEvent(MenusSeen::DashboardActivated);
	CHECK(s.OnEvent(MenusSeen::DashboardDeactivated) && s.Any());
	s.OnEvent(MenusSeen::DashboardActivated);
	CHECK(s.OnEvent(MenusSeen::KeyboardClosed) && s.Any());
	CHECK(s.OnEvent(MenusSeen::DashboardDeactivated) && !s.Any());
	printf("ok\n");
	return 0;
}
