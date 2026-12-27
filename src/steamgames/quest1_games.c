// quest1_games: preloaded into Proton and the PC game it runs (q1-proton, docs/pc-games.md). gcc -shared -fPIC, with -ldl
//
// Two parts, neither of them for one game:
//   quest1_games_waitv.h   threads wait for each other without a detour through wineserver
//   quest1_games_vr.h      a VR game gets a picture size and a display rate that this headset can keep up with
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stddef.h>
#include <string.h>

#include "quest1_games_vr.h"
#include "quest1_games_waitv.h"

#define EXPORT __attribute__((visibility("default")))

// Proton opens SteamVR's client by its path: its table is changed before Proton asks it for anything.
EXPORT void *dlopen(const char *file, int mode)
{
	static void *(*next)(const char *, int);
	if (!next)
		next = (void *(*)(const char *, int))dlsym(RTLD_NEXT, "dlopen");
	void *h = next(file, mode);
	static const char client[] = "/linuxarm64/vrclient.so";
	size_t n = file ? strlen(file) : 0;
	if (h && n >= sizeof(client) - 1 && !strcmp(file + n - (sizeof(client) - 1), client)) {
		void *(*factory)(const char *, int *) = (void *(*)(const char *, int *))dlsym(h, "VRClientCoreFactory");
		int error = 0;
		if (factory)
			vr_hook_client(factory("IVRClientCore_003", &error));
	}
	return h;
}

// libc's syscall() takes any number of arguments: on arm64 the first eight are in registers either way.
EXPORT long games_syscall(long n, long a, long b, long c, long d, long e, long f) __asm__("syscall");
long games_syscall(long n, long a, long b, long c, long d, long e, long f)
{
	return waitv_syscall(n, a, b, c, d, e, f);
}
