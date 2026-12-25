// quest_game.h: the left menu button belongs to a Quest game while one runs (docs/quest-games.md, "The menu button").
// Meta's contract: the left Menu button is the game's, the right Oculus button alone the system's. At all other times the
// left one opens SteamVR's dashboard as before. A press goes where it began, to its release.
#pragma once
#include <cstdio>
#include <cstring>
#include <string>

namespace q1game {

//! encore-run leaves the PID of the game's program (encore-cli) in this file. It counts while that process is there and is
//! that program: a game that crashed, or a launcher killed with its file left behind, leaves the button to the system.
inline bool Runs(const char *file, const char *proc = "/proc")
{
	long pid = 0;
	FILE *f = fopen(file, "r");
	if (!f)
		return false;
	const bool read = fscanf(f, "%ld", &pid) == 1;
	fclose(f);
	if (!read || pid <= 0)
		return false;
	char name[32] = "";
	f = fopen((std::string(proc) + "/" + std::to_string(pid) + "/comm").c_str(), "r");
	if (!f)
		return false;
	const bool got = fgets(name, sizeof(name), f) != nullptr;
	fclose(f);
	return got && !strcmp(name, "encore-cli\n");
}

//! The running game's application key in SteamVR, which encore-run leaves in this file; empty: not there (yet)
inline std::string Key(const char *file)
{
	char key[128] = "";
	if (FILE *f = fopen(file, "r")) {
		if (fscanf(f, "%127[A-Za-z0-9._-]", key) != 1)
			key[0] = 0;
		fclose(f);
	}
	return key;
}

//! The left button's presses: where each one goes is settled when it begins
struct Press
{
	bool down = false, toGame = false;
	//! true: this state of the button is the game's (/input/menu), else the system's (/input/system)
	bool ToGame(bool pressed, bool gameRuns)
	{
		if (pressed && !down)
			toGame = gameRuns;
		down = pressed;
		return pressed && toGame;
	}
};

} // namespace q1game
