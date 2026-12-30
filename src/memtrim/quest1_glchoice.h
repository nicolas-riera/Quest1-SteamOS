// OpenGL on the GPU (src/freedreno-mesa) is on for all that Steam starts: steam-q1 starts Steam through quest1-freedreno-run, which
// names the library in the environment (device/holo-freedreno.sh). Here it is taken back out, for what must not have it:
// - a game whose launch options say QUEST1_FREEDRENO=0, or LIBGL_ALWAYS_SOFTWARE=1, which is asked for on any Linux: that library has
//   no software renderer, so the game would have no OpenGL at all;
// - SteamVR's programs: their units have an environment of their own, but SteamVR's client library starts a vrserver from whatever asks
//   for one while there is none (holo-frame-mode.sh), Steam and its games included. Its web pages stalled for 38 s with the
//   library (docs/freedreno-kgsl.md, 2026-12-27).
// The process that sees it first (Steam's reaper, for a game) has its own library path from its start already: what it starts, the
// container and the game, has the system's Mesa. The words are cut out in place, so that main() and a shell see the same.
#pragma once
#include <stdlib.h>
#include <string.h>

#define GLCHOICE_DIR "/opt/quest1-freedreno"

//! Mesa's idea of a switch that is off (debug_get_bool_option)
static int glchoice_off(const char *v)
{
	static const char *const off[] = {"", "0", "n", "no", "f", "false"};
	for (size_t i = 0; v && i < sizeof(off) / sizeof(off[0]); i++)
		if (!strcmp(v, off[i]))
			return 1;
	return !v;
}

//! Takes each `path` out of the list that variable `name` holds
static void glchoice_cut(const char *name, const char *path)
{
	char *list = getenv(name);
	const size_t n = strlen(path);
	for (char *p = list; p && *p;) {
		char *end = strchrnul(p, ':');
		if ((size_t)(end - p) != n || strncmp(p, path, n)) {
			p = *end ? end + 1 : end;
			continue;
		}
		if (*end) {
			memmove(p, end + 1, strlen(end + 1) + 1);
			continue;
		}
		p[p > list ? -1 : 0] = 0; // the last one: with the colon before it
		return;
	}
}

//! Whether `path` is in the list that variable `name` holds
static int glchoice_has(const char *name, const char *path)
{
	const char *list = getenv(name);
	const size_t n = strlen(path);
	for (const char *p = list; p; p = strchr(p, ':') ? strchr(p, ':') + 1 : NULL)
		if (!strncmp(p, path, n) && (!p[n] || p[n] == ':'))
			return 1;
	return 0;
}

//! The process that Steam starts a game with. Steam gives a game library paths of its own, without the library's, and on arm64 nothing puts
//! SYSTEM_LD_LIBRARY_PATH back (pressure-vessel-unruntime does so in the Steam Runtime of x86 only): a game in a container had llvmpipe (Geometry
//! Dash, 3.1 cores for it, 2026-12-30). The container takes the OpenGL that LD_LIBRARY_PATH leads to.
//! And Mesa says OpenGL 3.1 for this chip, which has no geometry shaders: most games ask for a 3.2 or 3.3 and few use those, so they are given it.
static void glchoice_game(void)
{
	const char *was = getenv("LD_LIBRARY_PATH");
	if (!glchoice_has("SYSTEM_LD_LIBRARY_PATH", GLCHOICE_DIR "/lib"))
		return; // the library is not there, or the session has it off
	if (!glchoice_has("LD_LIBRARY_PATH", GLCHOICE_DIR "/lib")) {
		char *now = malloc((was ? strlen(was) : 0) + sizeof(":" GLCHOICE_DIR "/lib"));
		if (!now)
			return;
		strcpy(now, was ? was : "");
		strcat(now, was && *was ? ":" GLCHOICE_DIR "/lib" : GLCHOICE_DIR "/lib");
		setenv("LD_LIBRARY_PATH", now, 1);
		free(now);
	}
	setenv("MESA_GL_VERSION_OVERRIDE", "3.3", 0); // (a game's launch options may say another)
}

//! At the start of each of Steam's processes, before main. exe: the program's path
static void glchoice_init(const char *exe)
{
	const char *on = getenv("QUEST1_FREEDRENO"), *base = strrchr(exe, '/');
	if (!(on && !strcmp(on, "0")) && glchoice_off(getenv("LIBGL_ALWAYS_SOFTWARE")) && strncmp(exe, "/opt/steamvr/", 13)) {
		if (base && !strcmp(base, "/reaper"))
			glchoice_game();
		return;
	}
	glchoice_cut("LD_LIBRARY_PATH", GLCHOICE_DIR "/lib");
	glchoice_cut("SYSTEM_LD_LIBRARY_PATH", GLCHOICE_DIR "/lib");
	glchoice_cut("PRESSURE_VESSEL_FILESYSTEMS_RO", GLCHOICE_DIR);
}
