// libquest1_streamovr.so: libopenvr_api.so for Steam's stream client, and for it only (it is found under that name in
// /usr/local/lib/quest1-streamclient, first in the client's library path, see quest1_streamclient.c). Everything goes
// to Valve's libopenvr_api.so next to the client, except one call: DestroyOverlay on a dashboard overlay.
//
// Why (2026-12-12, SteamVR 2.19.3): vrcompositor frees a texture twice when a client destroys a dashboard overlay that
// the dashboard has drawn. The dashboard's slot for that overlay holds vrcompositor's own copy of the overlay's
// picture (its mip-mapped texture) twice: once through a "level of detail" view, and the texture itself in a second
// field. Clearing the slot (0x70400, from the per-frame release list at 0x64dcc) releases both, but ReleaseTexture
// (0x2deaa0) nulls the field only when the count reaches 0, and the overlay still holds the texture at that moment
// (it lets it go ~0.1-3 s later): the second field keeps the pointer, and the next clear or set of that slot (the next
// overlay given the same index) releases it again. After that, a freed texture and its shared image are used, and
// either the next overlay's import jumps into freed memory or vrcompositor dies with "double free or corruption". Seen
// with gdb (vrcompositor started under it, ovloop: three dashboard overlays made, shown and destroyed), and in the
// cores of the 2D stream's exits (2026-12-02/03, 2026-12-12 17:19 and 19:14).
// SDL's OpenVR video driver, which the client draws with, makes one dashboard overlay, shows the dashboard on it, and
// destroys it in SDL_VideoQuit just before the client exits: the crash at the end of a stream. When a client exits
// with its overlay alive, SteamVR destroys the overlay itself ("because that process disconnected"), and that path
// does not free the texture twice (ovloop, one overlay per process: hidden and left to the exit, no crash; destroyed,
// the crash at the 2nd or 3rd process). So DestroyOverlay of a dashboard overlay here leaves it to the exit, which
// comes right after (HideOverlay can't take it away before: a dashboard overlay's visibility is the dashboard's,
// PermissionDenied). Other overlays are destroyed as asked.
//
// When Valve changes the interface (another IVROverlay version), the table is given as it is: the client works, and
// the crash is back. Check this file after a SteamVR update (docs/streaming.md).
#define _GNU_SOURCE
#include <dlfcn.h>
#include <limits.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define EXPORT __attribute__((visibility("default")))

// IVROverlay_026's function table (openvr_capi.h, the version SDL 3 asks for): 82 entries, DestroyOverlay is the 3rd,
// CreateDashboardOverlay the 68th
#define OVERLAY_TABLE "FnTable:IVROverlay_026"
#define TABLE_SIZE 82
#define SLOT_DESTROY 2
#define SLOT_CREATE_DASHBOARD 67

typedef uint64_t handle_t;
typedef int (*destroy_t)(handle_t);
typedef int (*create_dashboard_t)(const char *, const char *, handle_t *, handle_t *);

static void *real_lib;
static pthread_once_t real_once = PTHREAD_ONCE_INIT;

static void *real(const char *name)
{
	return real_lib ? dlsym(real_lib, name) : NULL;
}

// Valve's library: next to the client, or where SDL is, or in another directory of the library path; never this one
static bool try_lib(const char *dir)
{
	char path[PATH_MAX];
	if (!dir || !*dir || snprintf(path, sizeof(path), "%s/libopenvr_api.so", dir) >= (int)sizeof(path))
		return false;
	Dl_info self;
	char a[PATH_MAX], b[PATH_MAX];
	if (!dladdr((void *)try_lib, &self) || !realpath(path, a) || !realpath(self.dli_fname, b) || !strcmp(a, b))
		return false;
	real_lib = dlopen(a, RTLD_NOW | RTLD_LOCAL);
	return real_lib != NULL;
}

static void find_real(void)
{
	char exe[PATH_MAX];
	ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
	if (n > 0) {
		exe[n] = 0;
		char *slash = strrchr(exe, '/');
		if (slash) {
			*slash = 0;
			if (try_lib(exe))
				return;
		}
	}
	Dl_info sdl;
	void *sym = dlsym(RTLD_DEFAULT, "SDL_Init");
	if (sym && dladdr(sym, &sdl) && sdl.dli_fname) {
		char dir[PATH_MAX];
		snprintf(dir, sizeof(dir), "%s", sdl.dli_fname);
		char *slash = strrchr(dir, '/');
		if (slash) {
			*slash = 0;
			if (try_lib(dir))
				return;
		}
	}
	const char *llp = getenv("LD_LIBRARY_PATH");
	if (llp) {
		char *list = strdup(llp), *save = NULL;
		for (char *d = list ? strtok_r(list, ":", &save) : NULL; d; d = strtok_r(NULL, ":", &save))
			if (try_lib(d))
				break;
		free(list);
	}
	if (!real_lib)
		fprintf(stderr, "quest1_streamovr: Valve's libopenvr_api.so not found: OpenVR unavailable\n");
}

static void load(void)
{
	pthread_once(&real_once, find_real);
}

// The dashboard overlays this client made, and the table it is given
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static handle_t dashboard[16];
static void *table[TABLE_SIZE];
static void *table_from;
static destroy_t real_destroy;
static create_dashboard_t real_create_dashboard;

static int create_dashboard(const char *key, const char *name, handle_t *main, handle_t *thumb)
{
	int e = real_create_dashboard(key, name, main, thumb);
	if (e == 0 && main) {
		pthread_mutex_lock(&lock);
		for (unsigned i = 0; i < sizeof(dashboard) / sizeof(dashboard[0]); i++)
			if (!dashboard[i]) {
				dashboard[i] = *main;
				break;
			}
		pthread_mutex_unlock(&lock);
	}
	return e;
}

static int destroy(handle_t h)
{
	bool parked = false;
	pthread_mutex_lock(&lock);
	for (unsigned i = 0; h && i < sizeof(dashboard) / sizeof(dashboard[0]); i++)
		if (dashboard[i] == h) {
			dashboard[i] = 0;
			parked = true;
			break;
		}
	pthread_mutex_unlock(&lock);
	if (!parked)
		return real_destroy(h);
	fprintf(stderr, "quest1_streamovr: dashboard overlay %llx left to the exit: vrcompositor frees its texture twice "
			"on DestroyOverlay\n", (unsigned long long)h);
	return 0;
}

static void *overlay_table(void *t)
{
	pthread_mutex_lock(&lock);
	if (table_from != t) {
		memcpy(table, t, sizeof(table));
		real_destroy = (destroy_t)table[SLOT_DESTROY];
		real_create_dashboard = (create_dashboard_t)table[SLOT_CREATE_DASHBOARD];
		if (real_destroy && real_create_dashboard) {
			table[SLOT_DESTROY] = (void *)destroy;
			table[SLOT_CREATE_DASHBOARD] = (void *)create_dashboard;
			table_from = t;
		}
	}
	void *r = table_from == t ? (void *)table : t;
	pthread_mutex_unlock(&lock);
	return r;
}

EXPORT void *VR_GetGenericInterface(const char *version, int *err)
{
	load();
	void *(*f)(const char *, int *) = real("VR_GetGenericInterface");
	if (!f) {
		if (err)
			*err = 105; // VRInitError_Init_InterfaceNotFound
		return NULL;
	}
	void *p = f(version, err);
	if (p && version && !strcmp(version, OVERLAY_TABLE))
		return overlay_table(p);
	return p;
}

// The rest of libopenvr_api.so's exports, passed through
EXPORT intptr_t VR_InitInternal(int *err, int type)
{
	load();
	intptr_t (*f)(int *, int) = real("VR_InitInternal");
	if (f)
		return f(err, type);
	if (err)
		*err = 100; // VRInitError_Init_InstallationNotFound
	return 0;
}

EXPORT intptr_t VR_InitInternal2(int *err, int type, const char *startup)
{
	load();
	intptr_t (*f)(int *, int, const char *) = real("VR_InitInternal2");
	if (f)
		return f(err, type, startup);
	if (err)
		*err = 100;
	return 0;
}

EXPORT void VR_ShutdownInternal(void)
{
	load();
	void (*f)(void) = real("VR_ShutdownInternal");
	if (f)
		f();
}

EXPORT bool VR_IsHmdPresent(void)
{
	load();
	bool (*f)(void) = real("VR_IsHmdPresent");
	return f && f();
}

EXPORT bool VR_IsRuntimeInstalled(void)
{
	load();
	bool (*f)(void) = real("VR_IsRuntimeInstalled");
	return f && f();
}

EXPORT const char *VR_RuntimePath(void)
{
	load();
	const char *(*f)(void) = real("VR_RuntimePath");
	return f ? f() : NULL;
}

EXPORT bool VR_GetRuntimePath(char *buf, uint32_t size, uint32_t *needed)
{
	load();
	bool (*f)(char *, uint32_t, uint32_t *) = real("VR_GetRuntimePath");
	return f && f(buf, size, needed);
}

EXPORT const char *VR_GetVRInitErrorAsSymbol(int e)
{
	load();
	const char *(*f)(int) = real("VR_GetVRInitErrorAsSymbol");
	return f ? f(e) : "VRInitError_Init_InstallationNotFound";
}

EXPORT const char *VR_GetVRInitErrorAsEnglishDescription(int e)
{
	load();
	const char *(*f)(int) = real("VR_GetVRInitErrorAsEnglishDescription");
	return f ? f(e) : "Valve's libopenvr_api.so not found";
}

EXPORT const char *VR_GetStringForHmdError(int e)
{
	load();
	const char *(*f)(int) = real("VR_GetStringForHmdError");
	return f ? f(e) : "Valve's libopenvr_api.so not found";
}

EXPORT bool VR_IsInterfaceVersionValid(const char *version)
{
	load();
	bool (*f)(const char *) = real("VR_IsInterfaceVersionValid");
	return f && f(version);
}

EXPORT uint32_t VR_GetInitToken(void)
{
	load();
	uint32_t (*f)(void) = real("VR_GetInitToken");
	return f ? f() : 0;
}
