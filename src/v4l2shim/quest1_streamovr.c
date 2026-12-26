// libquest1_streamovr.so: libopenvr_api.so for Steam's stream client, and for it only (it is found under that name in
// /usr/local/lib/quest1-streamclient, first in the client's library path, see quest1_streamclient.c). Everything goes
// to Valve's libopenvr_api.so next to the client, except DestroyOverlay on a dashboard overlay, the wait for SteamVR's next frame, and
// a gamepad's vibration (quest1_pad_rumble.h), in the C++ interface and in the C function table: SDL's gamepad code asks for the latter.
//
// Why DestroyOverlay (2026-12-12, SteamVR 2.19.3): vrcompositor frees a texture twice when a client destroys a dashboard overlay that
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
// The wait (2026-12-25, issue #184): quest1_stream_pace.h. And every 10 s the client's log line says how many pictures it handed to
// SteamVR, how long the panels kept each, and where the time went: Steam's own log on the PC has only averages of a whole session.
//
// When Valve changes the interface (another IVROverlay version), the table is given as it is: the client works,
// waits as SDL asks, and the crash is back. Check this file after a SteamVR update (docs/streaming.md).
#define _GNU_SOURCE
#include <dlfcn.h>
#include <limits.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "quest1_pad_rumble.h"
#include "quest1_stream_pace.h"

#define EXPORT __attribute__((visibility("default")))

// IVROverlay_026's function table (openvr_capi.h, the version SDL 3 asks for): 82 entries, DestroyOverlay is the 3rd,
// WaitFrameSync the 48th, SetOverlayTexture the 61st, CreateDashboardOverlay the 68th
#define OVERLAY_TABLE "FnTable:IVROverlay_026"
#define TABLE_SIZE 82
#define SLOT_DESTROY 2
#define SLOT_WAIT_FRAME 47
#define SLOT_SET_TEXTURE 60
#define SLOT_CREATE_DASHBOARD 67
// IVRSystem_022's (the same SDL's): GetFloatTrackedDeviceProperty is the 23rd
#define SYSTEM_TABLE "FnTable:IVRSystem_022"
#define SLOT_GET_FLOAT 22
#define PROP_DISPLAY_FREQUENCY 2002

typedef uint64_t handle_t;
typedef int (*destroy_t)(handle_t);
typedef int (*create_dashboard_t)(const char *, const char *, handle_t *, handle_t *);
typedef int (*wait_frame_t)(uint32_t);
typedef int (*set_texture_t)(handle_t, void *);
typedef float (*get_float_t)(uint32_t, int, int *);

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
static wait_frame_t real_wait_frame;
static set_texture_t real_set_texture;
static get_float_t get_float; // NULL with another IVRSystem version: the rate is not known, and every wait is done

// The client's thread that draws, alone: SDL's swap makes both calls
static __thread struct q1_stream_pace pace;
static __thread uint64_t rate_ns; // when the rate was last asked for

static uint64_t now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

static bool is_dashboard(handle_t h)
{
	bool is = false;
	pthread_mutex_lock(&lock);
	for (unsigned i = 0; h && i < sizeof(dashboard) / sizeof(dashboard[0]); i++)
		is |= dashboard[i] == h;
	pthread_mutex_unlock(&lock);
	return is;
}

static int set_texture(handle_t h, void *texture)
{
	const uint64_t from = now_ns();
	const int e = real_set_texture(h, texture);
	if (!is_dashboard(h)) // (SDL's cursor)
		return e;
	const uint64_t now = now_ns();
	if (get_float && now - rate_ns > 1000000000ull) { // it can change during a stream
		rate_ns = now;
		int err = 0;
		const float hz = get_float(0, PROP_DISPLAY_FREQUENCY, &err);
		q1_stream_rate(&pace, err ? 0 : hz);
	}
	if (!pace.since_ns)
		q1_stream_report_over(&pace, now);
	q1_stream_picture(&pace, from, now);
	if (now - pace.since_ns >= 10000000000ull) {
		const double s = (double)(now - pace.since_ns) / 1e9, n = pace.pictures;
		fprintf(stderr, "quest1_streamovr: %.1f pictures a second at %.1f Hz, kept 1/2/3/4/more refreshes: %u/%u/%u/%u/%u; handed over in "
				"%.1f ms (at most %.1f), %u waits of %.1f ms, %u passed over\n",
		        n / s, pace.period_ns ? 1e9 / (double)pace.period_ns : 0, pace.held[0], pace.held[1], pace.held[2], pace.held[3], pace.held[4],
		        (double)pace.give_ns / n / 1e6, (double)pace.give_max_ns / 1e6, pace.waited,
		        pace.waited ? (double)pace.wait_ns / pace.waited / 1e6 : 0, pace.passed);
		q1_stream_report_over(&pace, now);
	}
	return e;
}

static int wait_frame(uint32_t timeout_ms)
{
	const uint64_t from = now_ns();
	const bool wait = q1_stream_waits(&pace, from);
	const int e = wait ? real_wait_frame(timeout_ms) : 0;
	q1_stream_waited(&pace, wait, from, now_ns());
	return e;
}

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
		real_wait_frame = (wait_frame_t)table[SLOT_WAIT_FRAME];
		real_set_texture = (set_texture_t)table[SLOT_SET_TEXTURE];
		if (real_destroy && real_create_dashboard && real_wait_frame && real_set_texture) {
			table[SLOT_DESTROY] = (void *)destroy;
			table[SLOT_WAIT_FRAME] = (void *)wait_frame;
			table[SLOT_SET_TEXTURE] = (void *)set_texture;
			table[SLOT_CREATE_DASHBOARD] = (void *)create_dashboard;
			table_from = t;
		}
	}
	void *r = table_from == t ? (void *)table : t;
	pthread_mutex_unlock(&lock);
	return r;
}

// The controllers' interface (openvr.h 2.5.1), its functions in their order: GetActionHandle the 3rd, TriggerHapticVibrationAction
// the 22nd. It is asked for two ways, both possible in one process: the C++ object, and the C function table ("FnTable:", the same
// order, no `self`), which SDL's gamepad code uses: hooking the object alone never reached it (2026-12-26, #197). Either is given a
// copy of its table with those two; Valve's library stays as it is. Below, a NULL `self` means the C table.
#define INPUT_VERSION "IVRInput_010"
#define INPUT_TABLE "FnTable:" INPUT_VERSION
#define INPUT_FUNCTIONS 32
#define SLOT_ACTION_HANDLE 2
#define SLOT_VIBRATE 21
typedef int (*action_handle_t)(void *, const char *, uint64_t *);
typedef int (*vibrate_t)(void *, uint64_t, float, float, float, float, uint64_t);
typedef int (*c_action_handle_t)(const char *, uint64_t *);
typedef int (*c_vibrate_t)(uint64_t, float, float, float, float, uint64_t);
static action_handle_t real_action_handle;
static vibrate_t real_vibrate;
static c_action_handle_t real_c_action_handle;
static c_vibrate_t real_c_vibrate;
static void *input_copy[INPUT_FUNCTIONS];
static void *input_from;
static uint64_t motor_action[2]; // the strong one (left controller), the weak one (right)
static struct q1_rumble motor[2];

static int action_handle(void *self, const char *name, uint64_t *handle)
{
	const int e = self ? real_action_handle(self, name, handle) : real_c_action_handle(name, handle);
	if (!e && name && handle) {
		pthread_mutex_lock(&lock);
		if (!strcmp(name, "/actions/virtualgamepad/out/haptic_left"))
			motor_action[0] = *handle;
		else if (!strcmp(name, "/actions/virtualgamepad/out/haptic_right"))
			motor_action[1] = *handle;
		pthread_mutex_unlock(&lock);
	}
	return e;
}

static int give(void *self, uint64_t action, float start_s, float duration_s, float frequency, float amplitude, uint64_t device)
{
	return self ? real_vibrate(self, action, start_s, duration_s, frequency, amplitude, device)
	            : real_c_vibrate(action, start_s, duration_s, frequency, amplitude, device);
}

static int vibrate(void *self, uint64_t action, float start_s, float duration_s, float frequency, float amplitude, uint64_t device)
{
	pthread_mutex_lock(&lock);
	const int side = action && action == motor_action[1];
	const uint64_t other = motor_action[!side];
	if (!action || action != motor_action[side] || !other || start_s > 0) {
		pthread_mutex_unlock(&lock);
		return give(self, action, start_s, duration_s, frequency, amplitude, device);
	}
	const struct q1_rumble r = q1_rumble_both(motor, side, (struct q1_rumble){0, duration_s, frequency, amplitude}, now_ns());
	pthread_mutex_unlock(&lock);
	static bool said;
	if (!said && r.amplitude > 0) {
		said = true;
		fprintf(stderr, "quest1_streamovr: the gamepad's vibration goes to both controllers\n");
	}
	give(self, other, 0, r.duration_s, r.frequency, r.amplitude, device);
	return give(self, action, 0, r.duration_s, r.frequency, r.amplitude, device);
}

static int c_action_handle(const char *name, uint64_t *handle)
{
	return action_handle(NULL, name, handle);
}

static int c_vibrate(uint64_t action, float start_s, float duration_s, float frequency, float amplitude, uint64_t device)
{
	return vibrate(NULL, action, start_s, duration_s, frequency, amplitude, device);
}

static void input_object(void *object)
{
	static void *copy[2 + INPUT_FUNCTIONS]; // (what C++ keeps before the functions comes first)
	pthread_mutex_lock(&lock);
	void ***table_of = object;
	if (*table_of != copy + 2) {
		memcpy(copy, *table_of - 2, sizeof(copy));
		real_action_handle = (action_handle_t)copy[2 + SLOT_ACTION_HANDLE];
		real_vibrate = (vibrate_t)copy[2 + SLOT_VIBRATE];
		copy[2 + SLOT_ACTION_HANDLE] = (void *)action_handle;
		copy[2 + SLOT_VIBRATE] = (void *)vibrate;
		*table_of = copy + 2;
	}
	pthread_mutex_unlock(&lock);
}

static void *input_table(void *t)
{
	pthread_mutex_lock(&lock);
	if (input_from != t) {
		memcpy(input_copy, t, sizeof(input_copy));
		real_c_action_handle = (c_action_handle_t)input_copy[SLOT_ACTION_HANDLE];
		real_c_vibrate = (c_vibrate_t)input_copy[SLOT_VIBRATE];
		if (real_c_action_handle && real_c_vibrate) {
			input_copy[SLOT_ACTION_HANDLE] = (void *)c_action_handle;
			input_copy[SLOT_VIBRATE] = (void *)c_vibrate;
			input_from = t;
		}
	}
	void *r = input_from == t ? (void *)input_copy : t;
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
	if (p && version && !strcmp(version, SYSTEM_TABLE))
		get_float = (get_float_t)((void **)p)[SLOT_GET_FLOAT];
	if (p && version && !strcmp(version, INPUT_VERSION))
		input_object(p);
	if (p && version && !strcmp(version, INPUT_TABLE))
		return input_table(p);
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
