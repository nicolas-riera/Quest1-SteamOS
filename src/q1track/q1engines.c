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
#include <strings.h>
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

/* The v72 engine's DSP layer (boltlib) loads libhexagon.so from the directory in BOLT_HEXAGON_LIBRARY_PATH when it is
 * set; the Quest 1's engine reads the same variable. The v72 engine needs its own libhexagon.so (q1hexagon.c: the
 * Quest 2's DSP interface is version 98, the Quest 1's 97), the Quest 1's engine Meta's: the variable is given to calls
 * from the v72 engine only. This getenv is the process's (this library is in the global group, see above); every other
 * name, and every other caller, gets libc's answer. */
#define V72_HEXAGON_DIR "/data/quest1/hexagon72"
EXPORT char *getenv(const char *name)
{
	static char *(*real)(const char *);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "getenv");
	if (name[0] == 'B' && !strcmp(name, "BOLT_HEXAGON_LIBRARY_PATH")) {
		Dl_info di;
		if (dladdr(__builtin_return_address(0), &di) && di.dli_fname && strstr(di.dli_fname, "_v72.so")) {
			static int said;
			if (!said && (said = 1))
				fprintf(stderr, "q1engines: v72 engine: its libhexagon.so from %s\n", V72_HEXAGON_DIR);
			return (char *)V72_HEXAGON_DIR;
		}
	}
	return real ? real(name) : NULL;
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

/* --- The v72 hands as the v8 HandTrackingCapability trackingservice knows (2026-12-08) ---
 *
 * Both engines wrap their hand tracker in a class named HandTrackingCapabilityTranslation. The Quest 1's is the v8
 * capability plus a v3 FrameSetConsumer (at +8, the cameras' frames go in there); the v72 one is a v4 FrameSetConsumer
 * plus HandTrackingState v4, HandTrackingApi v4 and v5 and HandTrackingSensors v3 (whose only method returns the v4
 * consumer). This object is the Quest 1's shape over the v72 one's interfaces. Slots, as trackingservice's
 * HandTrackingGlue calls them and as the two engines implement them (read in the binaries):
 *   v8 +0 getState, +8 setup, +16 start, +24 resume, +32 suspend, +40 stop, +48 tearDown: State v4 +24..+72, the
 *     same states (0 created, 1 set up, 2 started, 3 running); the v72 engine aborts on a call out of order.
 *   v8 +88 the v3 frame consumer (this + 8); +96 / +104 / +120 the pose / profile / prototype callbacks: Api v4 +24,
 *     +32, +40, the same function types but for the pose's extra data, HandTrackingExtraPoseDataV8 (2,488 bytes)
 *     where trackingservice reads a V6 (2,352): the default constructors of both set the same fields at the same
 *     offsets, the V8 adds a tail. Api v5 would convert to bigger structures, and registers the same slot: not used.
 *   v8 +112 setHandTrackingVersion: the v72 engine takes its version from its configuration: nothing to do.
 *   v8 +136..+184 and the consumer's +0..+48: setNumStreams, begin, end, setStreamConfig(i, cfg), two unused,
 *     consume(frames, n): the v4 consumer's +0, +24, +32, +40, +48, +56, +64, with the configuration (344 bytes) and
 *     the frames (112 -> 136 bytes) converted field for field as the v72 engine's own v4-to-v3 adapter does
 *     (visiontypes::FrameSetConsumerAdapter, 0x22b07c0 and 0x22b1070 in the v72 engine).
 */
#include "q1engines_head.c" /* the head pose the v72 hand tracker asks for */

#include "q1hands_wake.h" /* each hand result announced to q1handsd */

typedef void (*pose_cb)(void *ctx, const void *pose, const void *extra);

struct hands {
	const void *const *vt;      /* the v8 capability */
	const void *const *vt_cons; /* the v3 frame consumer (this + 8) */
	void *st, *api, *cons4;     /* the v72 engine's State v4, Api v4, v4 frame consumer */
	pose_cb pose_fn;
	void *pose_ctx;
	unsigned long poses, framesets, skipped;
	int64_t age_min[2];   /* the freshest frame set's age at its arrival, this window and the last (ns) */
	unsigned window, behind; /* frame sets in this window; frame sets skipped in a row */
	double age_sum;       /* ages of the frame sets given to the engine since the last log (ms) */
	int64_t given_mo;     /* the exposure of the frame set given last (CLOCK_MONOTONIC ns), 0 not known */
	double out_sum, told_sum; /* its age when the engine's result came, and once trackingservice had it, summed (ms) */
	unsigned long out_n;
	struct q1hands_wake *wake;
	int64_t wake_tried;
};

#define VCALL(obj, off, type) ((type)(*(void **)((*(char **)(obj)) + (off))))

static int h_state(struct hands *h) { return VCALL(h->st, 24, int (*)(void *))(h->st); }
static void h_step(struct hands *h, int off, const char *what)
{
	say("v72 hands: %s (state %d)", what, h_state(h));
	VCALL(h->st, off, void (*)(void *))(h->st);
}
static void h_setup(struct hands *h) { h_step(h, 32, "set up"); }
static void h_start(struct hands *h)
{
	head_hook(h->st); /* before the hand tracker takes its head data object (at its start) */
	h_step(h, 40, "start");
}
static void h_resume(struct hands *h) { h_step(h, 48, "resume"); }
static void h_suspend(struct hands *h) { h_step(h, 56, "suspend"); }
static void h_stop(struct hands *h) { h_step(h, 64, "stop"); }
static void h_teardown(struct hands *h)
{
	if (h_state(h) == 3)
		h_suspend(h);
	if (h_state(h) == 2)
		h_stop(h);
	if (h_state(h) == 1)
		h_step(h, 72, "tear down");
}
static long h_zero(void) { return 0; }
static void h_nothing(void) {}
static void *h_consumer(struct hands *h) { return &h->vt_cons; }

/* trackingservice has a new hand result: q1handsd reads it now instead of up to 11 ms later (q1hands_wake.h). q1handsd
 * makes the file, after trackingservice started: looked for every 2 s until it is there. */
static void h_announce(struct hands *h)
{
	const int64_t now = q1hands_wake_now();
	if (!h->wake && now - h->wake_tried > 2000000000LL) {
		h->wake_tried = now;
		h->wake = q1hands_wake_map(Q1HANDS_WAKE_PATH, 1);
		if (h->wake)
			say("v72 hands: results announced in %s, from %d", Q1HANDS_WAKE_PATH, (int)h->wake->results);
	}
	if (h->wake)
		q1hands_wake_signal(&h->wake->results);
}

/* The pose callback, through here to log what the first hands look like: the Quest 1's engine scales three floats of
 * each hand record (+20, +24, +28 of the 544 bytes at +8 and +552) by 0.001 before its callback; whether the v72 one
 * gives the same units is checked on these lines. */
static void h_pose(void *self, const void *pose, const void *extra)
{
	struct hands *h = self;
	unsigned long n = ++h->poses; /* the engine's one hand worker calls it */
	if (n <= 3 || n % 3000 == 0) {
		const unsigned char *p = pose;
		const float *a = (const float *)(p + 8 + 20), *b = (const float *)(p + 552 + 20);
		fprintf(stderr, "q1engines: v72 hands: pose %lu: status %u %u, %.4f %.4f %.4f / %.4f %.4f %.4f, extra[56] %d\n", n,
		        *(const unsigned *)(p + 8), *(const unsigned *)(p + 552), a[0], a[1], a[2], b[0], b[1], b[2],
		        *(const int *)((const char *)extra + 56));
	}
	const int64_t mo = __atomic_load_n(&h->given_mo, __ATOMIC_RELAXED), out = q1hands_wake_now();
	pose_cb fn = h->pose_fn;
	if (fn)
		fn(h->pose_ctx, pose, extra);
	h_announce(h);
	if (mo > 0) {
		h->out_sum += (out - mo) * 1e-6;
		h->told_sum += (q1hands_wake_now() - mo) * 1e-6;
		h->out_n++;
	}
}
static void h_set_pose(struct hands *h, pose_cb fn, void *ctx)
{
	h->pose_fn = fn;
	h->pose_ctx = ctx;
	VCALL(h->api, 24, void (*)(void *, pose_cb, void *))(h->api, fn ? h_pose : NULL, fn ? h : NULL);
}
static void h_set_profile(struct hands *h, void *fn, void *ctx)
{
	VCALL(h->api, 32, void (*)(void *, void *, void *))(h->api, fn, ctx);
}
static void h_set_proto(struct hands *h, void *fn, void *ctx)
{
	VCALL(h->api, 40, void (*)(void *, void *, void *))(h->api, fn, ctx);
}
static void h_set_version(struct hands *h, unsigned v) { say("v72 hands: version %s%d asked, the engine's own kept", "", (int)v); }

/* the frame consumer, on the object (v8 +136..) */
static void c_num(struct hands *h, unsigned n) { VCALL(h->cons4, 0, void (*)(void *, unsigned))(h->cons4, n); }
static void c_begin(struct hands *h) { VCALL(h->cons4, 24, void (*)(void *))(h->cons4); }
static void c_end(struct hands *h) { VCALL(h->cons4, 32, void (*)(void *))(h->cons4); }
static void c_unused1(struct hands *h, void *a, void *b) { VCALL(h->cons4, 48, void (*)(void *, void *, void *))(h->cons4, a, b); }
static void c_unused2(struct hands *h, void *a, void *b) { VCALL(h->cons4, 56, void (*)(void *, void *, void *))(h->cons4, a, b); }

#define CP(dst, doff, src, soff, n) memcpy((char *)(dst) + (doff), (const char *)(src) + (soff), (n))

static void blob_keep(unsigned char *data, size_t size, void *ctx) {}

/* OSSDK::Sensors::v3::ImageSensorConfiguration -> v4 (344 bytes each). The blobs ({data, size, ctx, deleter}) are
 * copied as they are: the engine copies the configuration it is given (its own malloc), and this one is never
 * destroyed, so the deleters stay the caller's to run. */
static void c_config(struct hands *h, unsigned i, const void *c3)
{
	unsigned char c4[344];
	memset(c4, 0, sizeof(c4));
	CP(c4, 0, c3, 0, 96);    /* blobs @0, @32, @64 */
	CP(c4, 96, c3, 96, 4);   /* i32 */
	CP(c4, 104, c3, 104, 64); /* blobs @104, @136 */
	CP(c4, 168, c3, 248, 32); /* blob moved */
	CP(c4, 200, c3, 280, 32); /* blob moved */
	CP(c4, 232, c3, 168, 8);
	CP(c4, 240, c3, 188, 2);
	CP(c4, 242, c3, 176, 2);
	CP(c4, 244, c3, 180, 2);
	CP(c4, 246, c3, 184, 2);
	CP(c4, 248, c3, 186, 2);
	CP(c4, 250, c3, 178, 2);
	CP(c4, 252, c3, 182, 2);
	CP(c4, 256, c3, 192, 8);
	CP(c4, 264, c3, 200, 32);
	CP(c4, 296, c3, 232, 8);
	CP(c4, 304, c3, 240, 1);
	CP(c4, 312, c3, 312, 32); /* blob */
	/* The device name (blob @0, "Monterey"): the v72 engine picks its camera configuration type from the first
	 * stream's, lowercased, in a table without the Quest 1 (hollywood, seacliff, eureka, panther, eltanin1, oatmeal,
	 * segundo; 0x17bdb10 aborts on "Could not find a matching camera config type", seen 2026-12-08). The Quest 2's,
	 * hollywood, has the same four 640x480 mono cameras; the cameras' calibration stays the Quest 1's (the JSON
	 * blobs @168 and @200). */
	static const char dev[] = "Hollywood";
	void *name[4] = {(void *)dev, (void *)(sizeof(dev) - 1), NULL, (void *)blob_keep};
	memcpy(c4, name, sizeof(name));
	{ /* what the engine is given, for the log: the 16-bit fields and the start of each blob */
		const unsigned short *u = (const unsigned short *)(c4 + 240);
		fprintf(stderr, "q1engines: v72 hands: stream %u: %u %u %u %u %u %u %u, i32 %d", i, u[0], u[1], u[2], u[3], u[4],
		        u[5], u[6], *(const int *)(c4 + 96));
		static const int blob[] = {0, 32, 64, 104, 136, 168, 200, 312};
		for (int k = 0; k < 8; k++) {
			const unsigned char *d = *(unsigned char *const *)(c4 + blob[k]);
			size_t n = *(const size_t *)(c4 + blob[k] + 8);
			fprintf(stderr, " | @%d %zu", blob[k], n);
			for (size_t j = 0; d && j < n && j < 24; j++)
				fprintf(stderr, (d[j] >= 32 && d[j] < 127) ? "%c" : "\\x%02x", d[j]);
		}
		fputc('\n', stderr);
	}
	VCALL(h->cons4, 40, void (*)(void *, unsigned, const void *))(h->cons4, i, c4);
}

/* OSSDK::Sensors::v3::ImageData (112 bytes) -> v4 (136 bytes); the pixels stay where they are (trackingservice's). */
static void c_frame(unsigned char *d, const unsigned char *s)
{
	memset(d, 0, 136);
	CP(d, 0, s, 92, 2);
	CP(d, 2, s, 80, 2);
	CP(d, 4, s, 84, 2);
	CP(d, 6, s, 88, 2);
	CP(d, 8, s, 90, 2);
	CP(d, 10, s, 82, 2);
	CP(d, 12, s, 86, 2);
	CP(d, 16, s, 96, 4);
	CP(d, 24, s, 104, 8);
	memset(d + 40, 0xff, 4);
	CP(d, 48, s, 0, 8);
	CP(d, 56, s, 8, 8);
	CP(d, 64, s, 16, 16);
	CP(d, 80, s, 32, 8);
	CP(d, 88, s, 40, 16);
	CP(d, 104, s, 56, 16);
	CP(d, 120, s, 72, 8);
	const double minus1 = -1.0;
	memcpy(d + 128, &minus1, 8);
}

/* Worn, 2026-12-08 (hands in view): the v72 engine takes ~30 ms per frame set in this call (up to 55-60 ms), on the
 * tracking CPUs, the cameras bring one every 33 ms: the frame sets queued in front of it, reached it 65-80 ms after
 * their exposure (37 ms without a queue) and its hands came out 105-160 ms old, 17-21 a second ("not fluid", user).
 * A frame set that arrives more than 25 ms older than the freshest ones of the last ~2 s is waiting behind the engine:
 * it is skipped (at most 3 in a row), so the engine works on the newest frames instead of catching up on old ones. */
#define STALE_NS 25000000LL
static int c_stale(struct hands *h, const unsigned char *items, size_t n)
{
	int64_t mo = 0;
	for (size_t i = 0; i < n && !mo; i++)
		mo = *(const int64_t *)(items + 112 * i + 48);
	if (mo <= 0)
		return 0;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	int64_t age = ts.tv_sec * 1000000000LL + ts.tv_nsec - mo;
	if (h->window == 0 || age < h->age_min[0])
		h->age_min[0] = age;
	if (++h->window >= 60) { /* ~2 s */
		h->age_min[1] = h->age_min[0];
		h->window = 0;
	}
	int64_t fresh = h->age_min[1] && h->age_min[1] < h->age_min[0] ? h->age_min[1] : h->age_min[0];
	if (age > fresh + STALE_NS && h->behind < 3) {
		h->behind++;
		h->skipped++;
		return 1;
	}
	h->behind = 0;
	h->age_sum += age * 1e-6;
	return 0;
}

static void expo_frames(const unsigned char *items, size_t n); /* q1engines_expo.c */

static void c_consume(struct hands *h, const unsigned char *items, size_t n)
{
	unsigned char local[8][136], *v4 = n <= 8 ? &local[0][0] : malloc(n * 136);
	if (!n || !v4)
		return;
	if (c_stale(h, items, n)) {
		if (v4 != &local[0][0])
			free(v4);
		return;
	}
	for (size_t i = 0; i < n; i++)
		c_frame(v4 + 136 * i, items + 112 * i);
	__atomic_store_n(&h->given_mo, *(const int64_t *)(items + 48), __ATOMIC_RELAXED);
	VCALL(h->cons4, 64, void (*)(void *, const void *, size_t))(h->cons4, v4, n);
	expo_frames(items, n); /* the hands' camera exposure (q1engines_expo.c) */
	if (v4 != &local[0][0])
		free(v4);
	/* how many frame sets went in and how many hand results came out, every 30 s or so (hands mode: ~30 a second) */
	unsigned long k = ++h->framesets;
	for (size_t i = 0; i < n; i++) { /* the head pose's clock (q1engines_head.c) */
		int64_t tr = *(const int64_t *)(items + 112 * i + 40), mo = *(const int64_t *)(items + 112 * i + 48);
		if (tr > 0 && mo > 0) {
			__atomic_store_n(&head_clock_offset, mo - tr, __ATOMIC_RELAXED);
			break;
		}
	}
	if (k == 1) { /* the frame times, for the head pose's clock */
		struct timespec mono;
		clock_gettime(CLOCK_MONOTONIC, &mono);
		for (int o = 32; o <= 72; o += 8)
			fprintf(stderr, "q1engines: v72 hands: frame v3+%d = %lld (monotonic now %lld)\n", o,
			        (long long)*(const int64_t *)(items + o), (long long)mono.tv_sec * 1000000000LL + mono.tv_nsec);
	}
	if (k == 1 || k % 1000 == 0) {
		fprintf(stderr, "q1engines: v72 hands: %lu frame sets of %zu frames in, %lu pose callbacks out, %lu stale ones "
		        "skipped; given at %.1f ms from their exposure on average\n", k, n, h->poses, h->skipped,
		        k > 1 ? h->age_sum / 1000 : h->age_sum);
		if (h->out_n)
			fprintf(stderr, "q1engines: v72 hands: results %.1f ms from the exposure out of the engine, %.1f given to "
			        "trackingservice\n", h->out_sum / h->out_n, h->told_sum / h->out_n);
		h->age_sum = h->out_sum = h->told_sum = 0;
		h->out_n = 0;
	}
}

/* the same, called on the consumer (this + 8) */
#define CONS(p) ((struct hands *)((char *)(p) - 8))
static void k_num(void *p, unsigned n) { c_num(CONS(p), n); }
static void k_begin(void *p) { c_begin(CONS(p)); }
static void k_end(void *p) { c_end(CONS(p)); }
static void k_config(void *p, unsigned i, const void *c3) { c_config(CONS(p), i, c3); }
static void k_unused1(void *p, void *a, void *b) { c_unused1(CONS(p), a, b); }
static void k_unused2(void *p, void *a, void *b) { c_unused2(CONS(p), a, b); }
static void k_consume(void *p, const unsigned char *items, size_t n) { c_consume(CONS(p), items, n); }

/* Itanium C++ vtables: offset-to-top and type info before the slots (no RTTI given; trackingservice does not cast) */
static const void *const hands_vt[] = {
	(void *)0, NULL,
	(void *)h_state, (void *)h_setup, (void *)h_start, (void *)h_resume, (void *)h_suspend, (void *)h_stop,
	(void *)h_teardown, (void *)h_zero, (void *)h_zero, (void *)h_nothing, (void *)h_nothing, (void *)h_consumer,
	(void *)h_set_pose, (void *)h_set_profile, (void *)h_set_version, (void *)h_set_proto, (void *)h_zero,
	(void *)c_num, (void *)c_begin, (void *)c_end, (void *)c_config, (void *)c_unused1, (void *)c_unused2,
	(void *)c_consume};
static const void *const cons_vt[] = {
	(void *)-8L, NULL,
	(void *)k_num, (void *)k_begin, (void *)k_end, (void *)k_config, (void *)k_unused1, (void *)k_unused2,
	(void *)k_consume, (void *)h_nothing, (void *)h_nothing};

static struct hands hands_obj;

/* The v72 hands for trackingservice, made once from the v72 registry; NULL if any piece is missing. */
static void *v72_hands(struct registry *r)
{
	if (hands_obj.vt)
		return &hands_obj;
	if (!r->v72)
		return NULL;
	getcap_fn get2 = *(getcap_fn *)((*(char **)r->v72) + 16);
	void *st = get2(r->v72, "HandTrackingState", 4), *api = get2(r->v72, "HandTrackingApi", 4),
	     *sens = get2(r->v72, "HandTrackingSensors", 3);
	void *cons4 = sens ? VCALL(sens, 24, void *(*)(void *))(sens) : NULL;
	if (!st || !api || !cons4) {
		say("v72 hands: the engine lacks %s, the Quest 1's hands kept", !st ? "HandTrackingState 4" : !api ?
		    "HandTrackingApi 4" : "HandTrackingSensors 3", 0);
		return NULL;
	}
	hands_obj.st = st, hands_obj.api = api, hands_obj.cons4 = cons4;
	hands_obj.vt = hands_vt + 2;
	hands_obj.vt_cons = cons_vt + 2;
	say("v72 hands: %s%d, given to trackingservice as HandTracking 8", "state ", h_state(&hands_obj));
	return &hands_obj;
}

#include "q1engines_expo.c" /* the hands' camera exposure from the v72 engine */

static void *getcap(struct registry *r, const char *name, int version)
{
	{ /* what trackingservice asks for, each name and version once (2026-12-21: to see its ExposureControl version) */
		static char seen[48][48];
		static int nseen;
		char key[48];
		snprintf(key, sizeof(key), "%s %d", name, version);
		int k = 0;
		while (k < nseen && strcmp(seen[k], key))
			k++;
		if (k == nseen && nseen < 48) {
			snprintf(seen[nseen++], sizeof(seen[0]), "%s", key);
			say("trackingservice asks for %s %d", name, version);
		}
	}
	if (version == 8 && !strcmp(name, "HandTracking")) {
		void *h = v72_hands(r);
		if (h)
			return h;
	}
	void *q1 = r->q1;
	void *cap = (*(getcap_fn *)((*(char **)q1) + 8))(q1, name, version);
	q1head_note_cap(cap); /* where the v72 hands find the Quest 1's head tracker (q1engines_head.c) */
	if (version == 2 && !strcmp(name, "ExposureControl"))
		expo_hook(r, cap);
	return cap;
}

static void names(struct registry *r, const char ***out, int *count)
{
	void *q1 = r->q1;
	(*(void (**)(void *, const char ***, int *))((*(char **)q1) + 16))(q1, out, count);
}

static void teardown(struct registry *r)
{
	if (hands_obj.vt) {
		h_teardown(&hands_obj);
		memset(&hands_obj, 0, sizeof(hands_obj));
	}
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
		/* the host's three device strings (words 4-6), with the Quest 1's name made the Quest 2's: the v72 engine
		 * throws on "monterey" when it sets the hands up ("Invalid string given", 2026-12-08), as it rejects it in
		 * the cameras' configuration (c_config) */
		static void *host72[10];
		static char dev72[3][64];
		memcpy(host72, host, sizeof(host72));
		for (int k = 4; k <= 6; k++) {
			const char *s = host72[k];
			say("host string: %s (word %d)", s ? s : "(null)", k);
			if (s && !strcasecmp(s, "monterey")) {
				snprintf(dev72[k - 4], sizeof(dev72[0]), "%s", s[0] == 'M' ? "Hollywood" : s[1] == 'O' ?
				         "HOLLYWOOD" : "hollywood");
				host72[k] = dev72[k - 4];
			}
		}
		r->v72 = v72e.create2(abi, host72, config);
		say("v72 engine: second registry %s", r->v72 ? "made" : "NOT made", 0);
	}
	return r;
}

EXPORT void capabilityRegistryDestroy(void *reg)
{
	if (reg)
		dtor_delete(reg);
}
