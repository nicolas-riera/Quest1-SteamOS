/*
 * q1engines: the tracking engine library trackingservice loads (libtrackingengines.so, its DT_NEEDED), in place of
 * Meta's Quest 1 engine: everything goes to that engine, and hand tracking can go to the Quest 2's v72 engine
 * (docs/hand-tracking.md, section 16). A bionic library, built like q1trackd (build.sh).
 *
 * The interface (read in Meta's binaries, 2026-12-08): trackingservice imports capabilityRegistryCreate,
 * capabilityRegistryDestroy and capabilityRegistryGetAbiVersion (ABI 36 in both engines). Create(36, host, config)
 * returns a registry object (a C++ object: its first word is its vtable) whose slot +8 is getCapability(name, version)
 * -> an interface pointer or NULL, slot +16 getNames(const char ***, int *) (gatekeeper names, registered by
 * trackingservice), slot +32 the deleting destructor. `host` is ten words of callbacks and strings that both engines
 * take as they are. The v72 engine keeps its hand tracking in its second registry (capabilityRegistryCreateV2, same
 * arguments; slot +16 of that one is getCapability on its new-generation capabilities: HandTrackingState v4,
 * HandTrackingApi v4/v5, HandTrackingSensors v3), not under the name trackingservice asks for ("HandTracking" v8).
 *
 * The engines are bound into trackingservice's mount namespace under /data (a path its linker namespace permits):
 * Q1_ENGINE (Meta's Quest 1 engine, hidden at /system/lib64 by this library) and V72_ENGINE (the installer's copy of
 * the Quest 2's, /usr/lib/quest1/hands-v72). Without V72_ENGINE everything is the Quest 1 engine's.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define EXPORT __attribute__((visibility("default")))
#define ABI 36
#define Q1_ENGINE "/data/quest1/engines/libtrackingengines_q1.so"
#define V72_ENGINE "/data/quest1/engines/libtrackingengines_v72.so"

/* The v72 engine is built for Android 12's bionic and needs this one function the Quest 1's (Android 10) lacks. A
 * library dlopen()ed with RTLD_LOCAL sees the global group and its own dependencies only, and an executable's
 * DT_NEEDED libraries are not in bionic's global group: this library is linked with -z global (DF_1_GLOBAL), which puts
 * it there (2026-12-08: without it, "cannot locate symbol pthread_cond_clockwait" inside trackingservice). */
int pthread_cond_timedwait_monotonic_np(pthread_cond_t *, pthread_mutex_t *, const struct timespec *);
EXPORT int pthread_cond_clockwait(pthread_cond_t *c, pthread_mutex_t *m, clockid_t clock, const struct timespec *t)
{
	return clock == CLOCK_MONOTONIC ? pthread_cond_timedwait_monotonic_np(c, m, t) : pthread_cond_timedwait(c, m, t);
}

typedef void *(*create_fn)(int abi, void *host, const char *config);
typedef void (*destroy_fn)(void *reg);
typedef void *(*getcap_fn)(void *reg, const char *name, int version);

struct engine {
	void *lib;
	create_fn create, create2;
	destroy_fn destroy, destroy2;
};

/* Our registry: the vtable layout of Meta's (slots 0 and 1 getCapability, 2 getNames, 3 and 4 destructors). */
struct registry {
	const void *const *vtable;
	void *q1;     /* the Quest 1 engine's registry */
	void *v72;    /* the v72 engine's second registry, or NULL */
};

static struct engine q1e, v72e;

static void say(const char *fmt, const char *a, int b)
{
	fprintf(stderr, "q1engines: ");
	fprintf(stderr, fmt, a, b);
	fputc('\n', stderr);
}

static int engine_open(struct engine *e, const char *path, int v2)
{
	e->lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
	if (!e->lib) {
		say("%s", dlerror(), 0);
		return 0;
	}
	e->create = (create_fn)dlsym(e->lib, "capabilityRegistryCreate");
	e->destroy = (destroy_fn)dlsym(e->lib, "capabilityRegistryDestroy");
	e->create2 = v2 ? (create_fn)dlsym(e->lib, "capabilityRegistryCreateV2") : NULL;
	e->destroy2 = v2 ? (destroy_fn)dlsym(e->lib, "capabilityRegistryDestroyV2") : NULL;
	if (!e->create || !e->destroy || (v2 && (!e->create2 || !e->destroy2))) {
		say("%s: not an engine of this interface", path, 0);
		return 0;
	}
	return 1;
}

static void *getcap(struct registry *r, const char *name, int version)
{
	void *q1 = r->q1;
	return (*(getcap_fn *)((*(char **)q1) + 8))(q1, name, version);
}

static void names(struct registry *r, const char ***out, int *count)
{
	void *q1 = r->q1;
	(*(void (**)(void *, const char ***, int *))((*(char **)q1) + 16))(q1, out, count);
}

static void teardown(struct registry *r)
{
	if (r->v72)
		v72e.destroy2(r->v72);
	if (r->q1)
		q1e.destroy(r->q1);
	r->v72 = r->q1 = NULL;
}

static void dtor(struct registry *r) { teardown(r); }
static void dtor_delete(struct registry *r)
{
	teardown(r);
	free(r);
}

static const void *const registry_vtable[] = {(void *)getcap, (void *)getcap, (void *)names, (void *)dtor,
                                              (void *)dtor_delete};

EXPORT int capabilityRegistryGetAbiVersion(void) { return ABI; }

EXPORT void *capabilityRegistryCreate(int abi, void *host, const char *config)
{
	if (abi != ABI)
		return NULL;
	if (!q1e.lib && !engine_open(&q1e, Q1_ENGINE, 0))
		return NULL;
	struct registry *r = calloc(1, sizeof(*r));
	if (!r)
		return NULL;
	r->vtable = registry_vtable;
	r->q1 = q1e.create(abi, host, config);
	if (!r->q1) {
		free(r);
		return NULL;
	}
	if (v72e.lib || engine_open(&v72e, V72_ENGINE, 1)) {
		r->v72 = v72e.create2(abi, host, config);
		say("v72 engine: second registry %s", r->v72 ? "made" : "NOT made", 0);
	}
	return r;
}

EXPORT void capabilityRegistryDestroy(void *reg)
{
	if (reg)
		dtor_delete(reg);
}
