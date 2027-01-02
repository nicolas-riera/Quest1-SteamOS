// quest1_games_sdl: SDL looks for controllers' input 250 times a second instead of 1000 (part of quest1_games.c)
//
// Wine's controller driver (winebus.sys, in winedevice.exe) waits for its events in SDL_WaitEventTimeout. Without a window of its own SDL has
// nothing to wait on there: it looks, sleeps for 1 ms and looks again, for as long as the game runs, with or without a controller: 1117
// wake-ups a second, 5.6 % of a core (2026-12-27, Sopwith VR). No hint of SDL's changes that. Its sleeps of 1 ms take 4 here: four looks a
// picture at 60 Hz. A VR game's controllers do not come this way at all (SteamVR).
#pragma once
#include <dlfcn.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#define SDL_NAP_NS 1000000
#define SDL_NAP_INSTEAD_NS 4000000

//! Whether this file is SDL itself (libSDL2-2.0.so.0 is a cover over libSDL3 in newer runtimes)
static inline bool sdl_is(const char *file)
{
	const char *name = file ? strrchr(file, '/') : NULL;
	name = name ? name + 1 : file;
	return name && (!strncmp(name, "libSDL3.so", 10) || !strncmp(name, "libSDL2-2.0.so", 14));
}

//! How long to sleep when asked for t: from is the caller's address
static inline struct timespec sdl_nap(const struct timespec *t, const void *from)
{
	static _Atomic(uintptr_t) yes = 1, no = 1; // the last caller that was SDL, and the last that was not (1: none yet)
	struct timespec s = *t;
	if (t->tv_sec || t->tv_nsec != SDL_NAP_NS)
		return s;
	const uintptr_t at = (uintptr_t)from;
	if (at != atomic_load_explicit(&yes, memory_order_relaxed)) {
		Dl_info in;
		if (at == atomic_load_explicit(&no, memory_order_relaxed))
			return s;
		const bool sdl = dladdr(from, &in) && sdl_is(in.dli_fname);
		atomic_store_explicit(sdl ? &yes : &no, at, memory_order_relaxed);
		if (!sdl)
			return s;
	}
	s.tv_nsec = SDL_NAP_INSTEAD_NS;
	return s;
}
