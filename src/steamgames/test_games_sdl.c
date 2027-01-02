// test_games_sdl: quest1_games_sdl.h. gcc -Wall -Wextra test_games_sdl.c -ldl && ./a.out
#define _GNU_SOURCE
#include "quest1_games_sdl.h"

#include <assert.h>
#include <stdio.h>

int main(void)
{
	assert(sdl_is("/usr/lib/aarch64-linux-gnu/libSDL3.so.0.4.20") && sdl_is("libSDL2-2.0.so.0") && !sdl_is(NULL));
	assert(!sdl_is("/x/libSDL3.so/winebus.so") && !sdl_is("/usr/lib/libSDL2_mixer-2.0.so.0") && !sdl_is(""));
	const struct timespec ms = {0, 1000000}, other = {0, 1000001}, second = {1, 1000000};
	for (int i = 0; i < 2; i++) { // not SDL: this program; the second time from what it remembers
		assert(sdl_nap(&ms, (const void *)main).tv_nsec == 1000000);
		assert(sdl_nap(&ms, NULL).tv_nsec == 1000000);
	}
	assert(sdl_nap(&other, (const void *)main).tv_nsec == 1000001 && sdl_nap(&second, (const void *)main).tv_sec == 1);
	void *h = dlopen("libSDL3.so.0", RTLD_NOW);
	void *f = h ? dlsym(h, "SDL_Delay") : NULL;
	for (int i = 0; f && i < 2; i++)
		assert(sdl_nap(&ms, f).tv_nsec == SDL_NAP_INSTEAD_NS && sdl_nap(&other, f).tv_nsec == 1000001);
	printf("ok%s\n", f ? "" : " (no SDL here)");
	return 0;
}
