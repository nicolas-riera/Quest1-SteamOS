// libquest1_steamhold.so, preloaded into vrserver (steamvr-q1, device/holo-steamvr.sh): Steam's client library is
// unloaded a moment later, so that Steam ending no longer takes SteamVR down with it.
//
// vrserver 2.19.3 uses Steam from two threads. As Steam goes away, one calls SteamAPI_Shutdown, which clears its
// pointers and at once dlcloses steamclient.so. The main thread calls SteamAPI_ReleaseCurrentThreadMemory in its loop
// (vrserver+0x2cf024, after a look at a flag, with no lock): when it is inside steamclient.so at that moment, the code
// it runs is unmapped under it. vrserver dies, and vrcompositor and the dashboard go with it. Seen on 2026-12-22, at the
// 20th of 20 Steam restarts in a row (docs/streaming.md); rare enough to have passed for a crash of something else.
//
// Valve's binaries are not changed. dlclose is wrapped here: for steamclient.so it waits HOLD_US first, long enough for a
// call that was under way to return (the pointers are cleared by then: no new one starts). Every other library is closed
// as usual.
//
// The wait must be in the caller. A first version returned at once and closed 3 s later from a thread: vrserver, which
// tries to reach Steam again every 0.5 s, got the old library back with its old state instead of a fresh one, and one of
// Steam's own threads crashed in it at the second restart.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <link.h>
#include <string.h>
#include <unistd.h>

#define HOLD_US 100000

typedef int (*dlclose_fn)(void *);

static int is_steamclient(void *handle)
{
	struct link_map *m = NULL;
	if (!handle || dlinfo(handle, RTLD_DI_LINKMAP, &m) != 0 || !m || !m->l_name)
		return 0;
	const char *slash = strrchr(m->l_name, '/');
	return strcmp(slash ? slash + 1 : m->l_name, "steamclient.so") == 0;
}

__attribute__((visibility("default"))) int dlclose(void *handle)
{
	if (is_steamclient(handle))
		usleep(HOLD_US);
	return ((dlclose_fn)dlsym(RTLD_NEXT, "dlclose"))(handle);
}
