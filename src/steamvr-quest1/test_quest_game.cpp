// quest_game.h: the menu button is the game's only while its program really runs, and a press stays where it began.
#include "quest_game.h"
#include <cassert>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>

static void put(const std::string &file, const char *text)
{
	FILE *f = fopen(file.c_str(), "w");
	assert(f);
	fputs(text, f);
	fclose(f);
}

int main()
{
	char dir[] = "/tmp/q1game-XXXXXX";
	assert(mkdtemp(dir));
	const std::string d = dir, flag = d + "/encore-game", proc = d + "/proc", p = proc + "/4242";
	mkdir(proc.c_str(), 0700);
	mkdir(p.c_str(), 0700);
	auto runs = [&] { return q1game::Runs(flag.c_str(), proc.c_str()); };
	assert(!runs()); // no game
	put(flag, "4242\n");
	assert(!runs()); // its process is gone: a crash, the launcher killed with the file left
	put(p + "/comm", "bash\n");
	assert(!runs()); // the number is another program's now
	put(p + "/comm", "encore-cli\n");
	assert(runs());
	put(flag, "");
	assert(!runs());
	put(flag, "-1");
	assert(!runs());

	// its key in SteamVR, from encore-run
	const std::string k = d + "/encore-game-key";
	assert(q1game::Key(k.c_str()).empty());
	put(k, "steam.app.1234567890\n");
	assert(q1game::Key(k.c_str()) == "steam.app.1234567890");
	put(k, "../x y\n");
	assert(q1game::Key(k.c_str()) == "..");
	put(k, "\n");
	assert(q1game::Key(k.c_str()).empty());

	q1game::Press press;
	assert(!press.ToGame(false, true));
	assert(press.ToGame(true, true));   // pressed during a game: the game's
	assert(press.ToGame(true, false));  // and to its release
	assert(!press.ToGame(false, false));
	assert(!press.ToGame(true, false)); // no game: the system's
	assert(!press.ToGame(true, true));  // a game starting under a held button takes nothing
	assert(!press.ToGame(false, true));
	assert(press.ToGame(true, true));
	for (const char *f : {"/proc/4242/comm", "/encore-game", "/encore-game-key"})
		unlink((d + f).c_str());
	rmdir(p.c_str()), rmdir(proc.c_str()), rmdir(dir);
	return 0;
}
