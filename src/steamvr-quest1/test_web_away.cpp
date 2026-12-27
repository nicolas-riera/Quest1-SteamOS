// web_away.h: a press asks for the menus once, and only while they are away
#include "web_away.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>

int main()
{
	char dir[] = "/tmp/q1awayXXXXXX";
	assert(mkdtemp(dir));
	const std::string away = std::string(dir) + "/away", asked = std::string(dir) + "/asked";
	const auto update = [&](q1away::Button &b, bool pressed) { return b.Update(pressed, away.c_str(), asked.c_str()); };
	q1away::Button b;
	assert(!update(b, true) && access(asked.c_str(), F_OK)); // the menus are there: SteamVR's own affair
	fclose(fopen(away.c_str(), "w"));
	assert(!update(b, true) && access(asked.c_str(), F_OK)); // held since before
	assert(!update(b, false) && update(b, true) && !access(asked.c_str(), F_OK));
	unlink(asked.c_str());
	assert(!update(b, true) && access(asked.c_str(), F_OK));
	unlink(away.c_str());
	assert(!rmdir(dir));
	puts("ok");
}
