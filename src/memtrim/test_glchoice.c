// quest1_glchoice.h: the OpenGL library leaves the environment for a game that does not want it and for SteamVR's programs, and for them alone.
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <stdio.h>

#include "quest1_glchoice.h"

#define L GLCHOICE_DIR "/lib"
#define SHIM "/usr/local/lib/quest1-vk-steam"
#define GAME "/home/steamos/.local/share/Steam/steamrtarm64/reaper"

static void given(const char *freedreno, const char *software)
{
	assert(!setenv("LD_LIBRARY_PATH", SHIM ":/steam:" L, 1) && !setenv("SYSTEM_LD_LIBRARY_PATH", L, 1));
	assert(!setenv("PRESSURE_VESSEL_FILESYSTEMS_RO", "/system:/opt/hybris:" GLCHOICE_DIR, 1));
	freedreno ? setenv("QUEST1_FREEDRENO", freedreno, 1) : unsetenv("QUEST1_FREEDRENO");
	software ? setenv("LIBGL_ALWAYS_SOFTWARE", software, 1) : unsetenv("LIBGL_ALWAYS_SOFTWARE");
}

static void has(const char *name, const char *value)
{
	if (strcmp(getenv(name), value)) {
		fprintf(stderr, "%s: %s, not %s\n", name, getenv(name), value);
		abort();
	}
}

static void has_it(int yes)
{
	has("LD_LIBRARY_PATH", yes ? SHIM ":/steam:" L : SHIM ":/steam");
	has("SYSTEM_LD_LIBRARY_PATH", yes ? L : "");
	has("PRESSURE_VESSEL_FILESYSTEMS_RO", yes ? "/system:/opt/hybris:" GLCHOICE_DIR : "/system:/opt/hybris");
}

static void cut(const char *from, const char *to)
{
	assert(!setenv("LIST", from, 1));
	glchoice_cut("LIST", L);
	has("LIST", to);
}

int main(void)
{
	static const struct { const char *freedreno, *software, *exe; int has_it; } T[] = {
		{NULL, NULL, GAME, 1}, {"1", "0", GAME, 1}, {NULL, "false", GAME, 1}, {NULL, "", GAME, 1},
		{"0", NULL, GAME, 0}, {NULL, "1", GAME, 0}, {"1", "true", GAME, 0},
		{NULL, NULL, "/opt/steamvr/bin/linuxarm64/vrserver", 0}, {NULL, NULL, "/opt/steamvr-other/x", 1},
	};
	for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
		given(T[i].freedreno, T[i].software);
		glchoice_init(T[i].exe);
		has_it(T[i].has_it);
	}
	// Steam starts a game with library paths of its own, without the library's: the reaper puts it back, and says OpenGL 3.3
	const char *const before[] = {"/steam:/video/", "", NULL}, *const after[] = {"/steam:/video/:" L, L, L};
	for (int i = 0; i < 3; i++) {
		given(NULL, NULL);
		before[i] ? setenv("LD_LIBRARY_PATH", before[i], 1) : unsetenv("LD_LIBRARY_PATH");
		unsetenv("MESA_GL_VERSION_OVERRIDE");
		glchoice_init("/steam/steam"); // not Steam itself
		assert(before[i] ? !strcmp(getenv("LD_LIBRARY_PATH"), before[i]) : !getenv("LD_LIBRARY_PATH"));
		assert(!getenv("MESA_GL_VERSION_OVERRIDE"));
		glchoice_init(GAME);
		has("LD_LIBRARY_PATH", after[i]);
		has("MESA_GL_VERSION_OVERRIDE", "3.3");
	}
	given("0", NULL);
	setenv("LD_LIBRARY_PATH", "/steam", 1), setenv("MESA_GL_VERSION_OVERRIDE", "4.1", 1);
	glchoice_init(GAME); // the game that says no
	has("LD_LIBRARY_PATH", "/steam");
	given(NULL, NULL);
	glchoice_init(GAME); // and one that says another version
	has("MESA_GL_VERSION_OVERRIDE", "4.1");
	unsetenv("SYSTEM_LD_LIBRARY_PATH"), setenv("LD_LIBRARY_PATH", "/steam", 1), unsetenv("MESA_GL_VERSION_OVERRIDE");
	glchoice_init(GAME); // the library is not there, or the session has it off
	has("LD_LIBRARY_PATH", "/steam");
	assert(!getenv("MESA_GL_VERSION_OVERRIDE"));
	cut(L ":/a:" L ":/b:" L, "/a:/b");
	cut(L ":" L, "");
	cut("/a:" L "/dri:" L "2", "/a:" L "/dri:" L "2");
	cut("", "");
	glchoice_cut("NOT_THERE", L);
	puts("ok");
	return 0;
}
