// menu_coming.h: the ring turns from the press, or the game's end, until the menu is there
#include "menu_coming.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

int main()
{
	MenuComing m;
	assert(!m.Update(false, false, true, 0) && !m.Update(false, false, false, 1)); // any other day
	assert(!m.Update(true, false, false, 2) && !m.Update(true, false, false, 3));  // away, and the game goes on
	assert(m.Update(true, true, false, 4));                                         // the button
	assert(m.Update(false, false, false, 5) && m.Update(false, false, false, 24));
	assert(!m.Update(false, false, true, 25) && !m.Update(false, false, false, 26)); // it is there, and closed again
	assert(!m.Update(true, false, false, 30) && m.Update(false, false, false, 31)); // the game is over
	assert(m.Update(false, false, false, 75) && !m.Update(false, false, false, 77)); // a menu that never came
	assert(!m.Update(false, false, false, 80, true) && !m.Update(false, false, false, 90, true)); // the menus are there: SteamVR's own panel says it
	assert(!m.Update(true, false, false, 100, true) && !m.Update(true, false, false, 101.5, true)); // a game that needs the memory loads
	assert(m.Update(true, false, false, 102, true) && m.Update(true, false, false, 150, true) && !m.Menu(150));
	assert(!m.Update(true, false, false, 150.5, false) && !m.Update(true, false, false, 151, true)); // its picture is there, and one late picture is no loading
	assert(m.Update(true, true, false, 151.5, true) && m.Menu(151.5));
	const auto px = Ring(64);
	const auto alpha = [&](int x, int y) { return px[(y * 64 + x) * 4 + 3]; };
	assert(px.size() == 64 * 64 * 4 && alpha(32, 32) == 0 && alpha(0, 0) == 0);
	assert(alpha(32, 32 + 24) > 180 && alpha(32, 32 - 24) > 50 && alpha(32, 32 - 24) < alpha(32, 32 + 24)); // it fades
	assert(alpha(32 - 24, 31) < 20 && alpha(32 - 24, 33) < 20);                                              // and is open there
	const auto x = Cross(64);
	const auto at = [&](int px, int py) { return &x[(py * 64 + px) * 4]; };
	assert(at(32, 32)[0] == 255 && at(26, 26)[0] == 255 && at(38, 26)[0] == 255 && at(32, 20)[0] < 40 && at(32, 20)[3] == 200); // white on a disc
	assert(at(0, 0)[3] == 0 && at(2, 32)[3] == 200 && at(20, 20)[0] < 40);
	Dwell d1; // pointed at, away and at again, then for long enough
	assert(d1.Update(true, 10) == 0 && d1.Update(true, 10.5) == 0.5 && d1.Update(false, 10.6) == 0 && d1.Update(true, 10.7) == 0);
	assert(d1.Update(true, 11.6) < 1 && d1.Update(true, 11.8) == 1 && Dot(32)[(16 * 32 + 16) * 4 + 3] == 255 && Dot(32)[3] == 0);
	// which game: encore-cli's number, of a process that is there and is that
	char dir[] = "/tmp/q1menuXXXXXX";
	assert(mkdtemp(dir));
	const std::string d = dir, file = d + "/game", folder = d + "/42", comm = folder + "/comm";
	const auto put = [](const std::string &p, const char *t) { FILE *f = fopen(p.c_str(), "w"); assert(f); fputs(t, f); fclose(f); };
	assert(EncoreGame(file.c_str(), dir) == 0);
	put(file, "42\n");
	assert(EncoreGame(file.c_str(), dir) == 0); // gone, its file left behind
	assert(!mkdir(folder.c_str(), 0755));
	put(comm, "bash\n");
	assert(EncoreGame(file.c_str(), dir) == 0);
	put(comm, "encore-cli\n");
	assert(EncoreGame(file.c_str(), dir) == 42);
	put(file, "1\n");
	assert(EncoreGame(file.c_str(), dir) == 0);
	unlink(comm.c_str()), rmdir(folder.c_str()), unlink(file.c_str()), rmdir(dir);
	puts("ok");
}
