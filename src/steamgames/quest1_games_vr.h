// quest1_games_vr.h: SteamVR's interfaces as Proton opens them for a game. Some functions of their C++ tables are replaced as the game asks
// for each interface:
//
// - The display rate that a slow game is told (quest1_games_rate.h). QUEST1_VR_RATE=off leaves it alone.
// - QUEST1_VR_PACE=2: a picture in every second refresh (quest1_games_pace.h). Off unless asked for.
// - QUEST1_VR_FOCUS=1: a game that missed that the dashboard closed is told so (quest1_games_focus.h). Off unless asked for.
// - QUEST1_VR_SIZE=1224x1360: the picture of each eye, when SteamVR's own is larger. SteamVR takes a picture of any size.
//
// Where the functions sit in each version was read from the calls in Proton 11's own vrclient.so (2026-12-26). A version that is not
// listed stays as it is. SteamVR's older interfaces call the newer ones, whose tables are changed too: only the game's own call counts.
#ifndef QUEST1_GAMES_VR_H
#define QUEST1_GAMES_VR_H
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "quest1_games_focus.h"
#include "quest1_games_pace.h"
#include "quest1_games_rate.h"

#define VR_DISPLAY_FREQUENCY 2002 // Prop_DisplayFrequency_Float
#define VR_GET_INTERFACE 3        // IVRClientCore_001 to _003: GetGenericInterface

typedef void **vr_table;
struct vr_slots {
	int size, rate, wait; //!< GetRecommendedRenderTargetSize, GetFloatTrackedDeviceProperty, WaitGetPoses; -1: not in this one
};

static bool vr_slots_of(const char *name, struct vr_slots *s)
{
	static const signed char rate[] = {-1, -1, -1, 19, 17, 18, 20, 21, -1, 20, 22, 22, 22, -1, 22, 22, 23, 23, -1, 23, 23, 23, 22, 22, -1, -1, 23};
	static const signed char wait[] = {-1, -1, -1, -1, -1, 6, 6, 5, 5, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, -1, 2, -1, 2, 2, 2, 2};
	unsigned v;
	char rest;
	*s = (struct vr_slots){-1, -1, -1};
	if (sscanf(name, "IVRSystem_%3u%c", &v, &rest) == 1 && v < sizeof(rate) && rate[v] >= 0) {
		s->rate = rate[v];
		s->size = v < 9;
	} else if (sscanf(name, "IVRCompositor_%3u%c", &v, &rest) == 1 && v < sizeof(wait) && wait[v] >= 0) {
		s->wait = wait[v];
	} else {
		return false;
	}
	return true;
}

//! "1224x1360", each side from 256 to 4096
static bool vr_size_of(const char *text, uint32_t size[2])
{
	char rest;
	return text && sscanf(text, "%4ux%4u%c", &size[0], &size[1], &rest) == 2 && size[0] >= 256 && size[0] <= 4096 && size[1] >= 256 &&
	       size[1] <= 4096;
}

// ---- the entries that were replaced

static struct {
	void *_Atomic *_Atomic at;
	void *was, *is;
} vr_entries[64];
static pthread_mutex_t vr_lock = PTHREAD_MUTEX_INITIALIZER;

static void vr_replace(vr_table *object, int slot, void *with)
{
	void *_Atomic *at = (void *_Atomic *)&(*object)[slot];
	const uintptr_t page = (uintptr_t)getpagesize();
	pthread_mutex_lock(&vr_lock);
	unsigned i = 0;
	while (i < sizeof(vr_entries) / sizeof(vr_entries[0]) && atomic_load(&vr_entries[i].at) && atomic_load(&vr_entries[i].at) != at)
		i++;
	// the page stays writable: it may hold more than tables
	if (i < sizeof(vr_entries) / sizeof(vr_entries[0]) && !atomic_load(&vr_entries[i].at) &&
	    !mprotect((void *)((uintptr_t)at & ~(page - 1)), page, PROT_READ | PROT_WRITE)) {
		vr_entries[i].was = atomic_load(at);
		vr_entries[i].is = with;
		atomic_store(&vr_entries[i].at, at);
		atomic_store(at, with);
	}
	pthread_mutex_unlock(&vr_lock);
}

//! What the object's table held where ours was called from: the first entry with `ours` from its start on (another table may follow it).
//! Only our own notes are read: the table of an object that is gone may be gone too.
static void *vr_original(vr_table *object, void *ours)
{
	void *_Atomic *first = NULL;
	void *was = NULL;
	for (unsigned i = 0; i < sizeof(vr_entries) / sizeof(vr_entries[0]); i++) {
		void *_Atomic *at = atomic_load(&vr_entries[i].at);
		if (at && at >= (void *_Atomic *)*object && (!first || at < first) && vr_entries[i].is == ours) {
			first = at;
			was = vr_entries[i].was;
		}
	}
	if (!was)
		abort(); // cannot be: we were called through one of them
	return was;
}

// ---- the functions

static __thread bool vr_inside;
static _Atomic int vr_divisor = 1;
static _Atomic float vr_panel; //!< the real rate; 0: no game has asked

static double vr_now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static float vr_get_float(vr_table *this, uint32_t device, int prop, int *error)
{
	float (*real)(vr_table *, uint32_t, int, int *) = (float (*)(vr_table *, uint32_t, int, int *))vr_original(this, (void *)vr_get_float);
	const bool first = !vr_inside;
	vr_inside = true;
	float v = real(this, device, prop, error);
	vr_inside = !first;
	if (!first || prop != VR_DISPLAY_FREQUENCY || device != 0 || !(v >= 30 && v <= 200))
		return v;
	atomic_store(&vr_panel, v);
	return v / (float)atomic_load(&vr_divisor);
}

static void vr_get_size(vr_table *this, uint32_t *width, uint32_t *height)
{
	((void (*)(vr_table *, uint32_t *, uint32_t *))vr_original(this, (void *)vr_get_size))(this, width, height);
	uint32_t want[2];
	if (width && height && vr_size_of(getenv("QUEST1_VR_SIZE"), want) && want[0] <= *width && want[1] <= *height) {
		*width = want[0];
		*height = want[1];
	}
}

static vr_table *_Atomic vr_system; //!< IVRSystem_012 to _021: GetTimeSinceLastVsync is its sixth function
#define VR_SINCE_VSYNC 5
static vr_table *_Atomic vr_timed[4]; //!< IVRCompositor_020 to _022, where GetFrameTiming was tried

static bool vr_is_timed(vr_table *compositor)
{
	for (int i = 0; i < 4; i++)
		if (atomic_load(&vr_timed[i]) == compositor)
			return true;
	return false;
}

//! How many refreshes a picture of a moment ago stayed for: IVRCompositor's GetFrameTiming (Compositor_FrameTiming: its size, the picture's
//! number, its presents, ...). The size is found by asking; 0: not known, or told before
#define VR_FRAME_TIMING 8
static unsigned vr_stayed(vr_table *compositor)
{
	static uint32_t size, last;
	static bool tried;
	uint32_t t[64] = {0};
	bool (*timing)(vr_table *, uint32_t *, uint32_t) = (bool (*)(vr_table *, uint32_t *, uint32_t))(*compositor)[VR_FRAME_TIMING];
	if (!tried) {
		for (uint32_t s = 168; s <= 192 && !size; s += 4) {
			t[0] = s;
			if (timing(compositor, t, 4))
				size = s;
		}
		tried = size != 0;
		if (!size)
			return 0;
		memset(t, 0, sizeof(t));
	}
	t[0] = size;
	if (!timing(compositor, t, 4) || t[1] == last)
		return 0;
	last = t[1];
	return t[2];
}

//! Before SteamVR is asked for the head's place, so that the place is a fresh one
static void vr_pace(vr_table *compositor)
{
	static struct pace pace;
	static bool read_it;
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	vr_table *system = atomic_load(&vr_system);
	if (!system || pthread_mutex_trylock(&lock))
		return;
	if (!read_it)
		pace = pace_of(getenv("QUEST1_VR_PACE")), read_it = true;
	double wait = 0;
	if (pace.every) {
		float since = -1;
		uint64_t count = 0;
		if (vr_is_timed(compositor) && pace_learn(&pace, vr_stayed(compositor)))
			fprintf(stderr, "[quest1_games] pictures now begin %.1f ms after a refresh\n", pace.phase * 1e3);
		if (((bool (*)(vr_table *, float *, uint64_t *))(*system)[VR_SINCE_VSYNC])(system, &since, &count))
			wait = pace_wait(&pace, vr_now(), count, since);
	}
	pthread_mutex_unlock(&lock);
	if (wait > 0)
		nanosleep(&(struct timespec){0, (long)(wait * 1e9)}, NULL);
}

static int vr_wait_poses(vr_table *this, void *render, uint32_t renders, void *game, uint32_t games)
{
	int (*real)(vr_table *, void *, uint32_t, void *, uint32_t) =
	    (int (*)(vr_table *, void *, uint32_t, void *, uint32_t))vr_original(this, (void *)vr_wait_poses);
	static struct rate rate = RATE_INIT;
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	const bool first = !vr_inside;
	if (first)
		vr_pace(this);
	vr_inside = true;
	int r = real(this, render, renders, game, games);
	vr_inside = !first;
	const float panel = atomic_load(&vr_panel);
	const char *off = getenv("QUEST1_VR_RATE");
	if (first && panel > 0 && !(off && !strcmp(off, "off")) && !pthread_mutex_trylock(&lock)) {
		atomic_store(&vr_divisor, rate_frame(&rate, vr_now(), panel));
		pthread_mutex_unlock(&lock);
	}
	return r;
}

// ---- who has the controllers (quest1_games_focus.h)

static struct {
	vr_table *_Atomic object;
	int available; //!< the slot of its IsInputAvailable
	struct focus is;
} vr_focus[4];
static pthread_mutex_t vr_focus_lock = PTHREAD_MUTEX_INITIALIZER;

//! IVRSystem's PollNextEvent and IsInputAvailable: looked up in Valve's headers and the plugin's own list; other versions are left alone
static bool vr_focus_slots(unsigned version, int *poll, int *available)
{
	*poll = 30;
	*available = version == 19 ? 39 : 42;
	return version == 19 || version == 26;
}

// VREvent_t on Linux: type, device, age, then the process it is about and the one before
static bool vr_poll(vr_table *this, uint32_t *event, uint32_t size)
{
	bool (*real)(vr_table *, uint32_t *, uint32_t) = (bool (*)(vr_table *, uint32_t *, uint32_t))vr_original(this, (void *)vr_poll);
	struct focus *f = NULL;
	int slot = 0;
	for (int i = 0; i < 4 && !f; i++)
		if (atomic_load(&vr_focus[i].object) == this)
			f = &vr_focus[i].is, slot = vr_focus[i].available;
	if (vr_inside || !f || !event || size < 20)
		return real(this, event, size);
	vr_inside = true; // an older interface asks a newer one, whose entry is ours too: that is the same question
	bool told = false;
	while (!told && real(this, event, size)) {
		pthread_mutex_lock(&vr_focus_lock);
		told = focus_event(f, event[0], event[3], event[4]);
		pthread_mutex_unlock(&vr_focus_lock);
		if (!told)
			fprintf(stderr, "[quest1_games] the dashboard took the controllers: not said twice\n");
	}
	if (!told && f->away) {
		const bool available = ((bool (*)(vr_table *))(*this)[slot])(this);
		pthread_mutex_lock(&vr_focus_lock);
		told = focus_missed(f, available, vr_now());
		pthread_mutex_unlock(&vr_focus_lock);
		if (told) {
			memset(event, 0, size);
			event[0] = FOCUS_RELEASED;
			event[1] = UINT32_MAX; // about no device
			fprintf(stderr, "[quest1_games] the game has the controllers again: said for SteamVR\n");
		}
	}
	vr_inside = false;
	return told;
}

static void vr_focus_on(vr_table *system, unsigned version)
{
	int poll, available;
	const char *on = getenv("QUEST1_VR_FOCUS");
	if (!on || strcmp(on, "1") || !vr_focus_slots(version, &poll, &available))
		return;
	pthread_mutex_lock(&vr_focus_lock);
	for (int i = 0; i < 4; i++) {
		vr_table *is = atomic_load(&vr_focus[i].object);
		if (!is) {
			vr_focus[i].available = available;
			atomic_store(&vr_focus[i].object, system);
			vr_replace(system, poll, (void *)vr_poll);
		}
		if (!is || is == system)
			break;
	}
	pthread_mutex_unlock(&vr_focus_lock);
}

static void *vr_get_interface(vr_table *this, const char *name, int *error)
{
	vr_table *o = ((void *(*)(vr_table *, const char *, int *))vr_original(this, (void *)vr_get_interface))(this, name, error);
	struct vr_slots s;
	if (o && name && vr_slots_of(name, &s)) {
		unsigned v;
		if (sscanf(name, "IVRSystem_%3u", &v) == 1 && v >= 12 && v < 22)
			atomic_store(&vr_system, o);
		if (sscanf(name, "IVRCompositor_%3u", &v) == 1 && v >= 20 && v <= 22) {
			vr_table *none = NULL;
			for (int i = 0; i < 4 && !vr_is_timed(o); i++, none = NULL)
				atomic_compare_exchange_strong(&vr_timed[i], &none, o);
		}
		if (sscanf(name, "IVRSystem_%3u", &v) == 1)
			vr_focus_on(o, v);
		if (s.rate >= 0)
			vr_replace(o, s.rate, (void *)vr_get_float);
		if (s.size >= 0)
			vr_replace(o, s.size, (void *)vr_get_size);
		if (s.wait >= 0)
			vr_replace(o, s.wait, (void *)vr_wait_poses);
	}
	return o;
}

//! SteamVR's IVRClientCore, or NULL
static void vr_hook_client(void *core)
{
	if (core)
		vr_replace(core, VR_GET_INTERFACE, (void *)vr_get_interface);
}
#endif
