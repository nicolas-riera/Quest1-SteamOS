/*
 * q1engines_head.c: part of q1engines.c (included there, not built alone). The head pose for the v72 hand tracker.
 *
 * The v72 engine's hand tracker asks, for every frame set, where the headset was when the cameras exposed it
 * (coretech::HandTrackingEngine, per-frame worker 0x16c7040, read 2026-12-08): from its own head tracker's data access
 * object (coretech::iot::InternalDataAccessImpl, the object at +616 of the engine's coretech::InsideOutDefaultTracking,
 * which the hand engine keeps at +1376). On the Quest 2 that head tracker runs; here the head is the Quest 1 engine's
 * and the v72 one is never started, so every answer is "no pose" and every frame was skipped ("Invalid headset
 * transform received, reset tracking histroy and skip this tracking frame!"). The three methods the hand tracker calls
 * on that object are answered here instead, by giving the object a copy of its vtable with them replaced (no code of
 * the engine is changed):
 *   +40 the headset at a time (ns), +16 the latest headset state: both a 0x78-byte record (u32 kind, i64 time, then
 *       the pose twice: x y z w and x y z in metres at +16/+32 and +64/+80; time -1 = none);
 *   +88 a fixed transform, 7 doubles (rotation x y z w, translation): identity.
 * The pose is the one the Quest 1's own hand tracker gets, from the Quest 1 engine's head tracker (below), at the very
 * time asked. Without it (another Quest 1 engine than the one read), libossdk's head from q1trackd's shared memory
 * (q1track_shm.h), taken back to the raw tracking space (q1trackd applies its room correction to what it publishes)
 * and carried to the asked time with its velocities.
 */
#include <fcntl.h>
#include <math.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "q1track_shm.h"

/* the engine's classes, as vtable addresses in the v72 engine (address points) */
#define V72_VT_HTENGINE 0x2515478
#define V72_VT_IOT 0x2524388
#define V72_VT_IOTDATA 0x2525098
#define V72_IOTDATA_SLOTS 64

struct headrec {
	uint32_t kind;
	uint32_t pad0;
	int64_t t_ns;
	float q[4], p[3];
	float pad1[5];
	float q2[4], p2[3];
	float pad2[7];
};
_Static_assert(sizeof(struct headrec) == 0x78, "headset record");

struct statictf {
	double d[7];
};

static const struct q1track_shm *head_shm;
static ino_t head_ino;

/* q1trackd makes its file anew at each start (a new inode): checked every 2 s and mapped again when it changed
 * (2026-12-12 review: mapped once, a q1trackd restarted alone left the hands on its last head pose for good). The old
 * mapping is left in place, a reader may still be in it (one page per restart). */
static const struct q1track_shm *head_map(void)
{
	static int64_t tried;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	int64_t now = ts.tv_sec * 1000000000LL + ts.tv_nsec;
	if (now - tried < 2000000000LL)
		return head_shm;
	tried = now;
	struct stat ps;
	if (head_shm && stat(Q1TRACK_SHM_PATH, &ps) == 0 && ps.st_ino == head_ino)
		return head_shm;
	int fd = open(Q1TRACK_SHM_PATH, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return head_shm;
	struct stat st;
	if (fstat(fd, &st) == 0 && (size_t)st.st_size >= sizeof(struct q1track_shm)) {
		void *m = mmap(NULL, sizeof(struct q1track_shm), PROT_READ, MAP_SHARED, fd, 0);
		if (m != MAP_FAILED) {
			head_shm = m;
			head_ino = st.st_ino;
		}
	}
	close(fd);
	return head_shm;
}

static void qmul(const float *a, const float *b, float *o) /* x y z w */
{
	float x = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
	float y = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
	float z = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
	float w = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
	o[0] = x, o[1] = y, o[2] = z, o[3] = w;
}

static void qrot(const float *q, const float *v, float *o)
{
	float p[4] = {v[0], v[1], v[2], 0}, c[4] = {-q[0], -q[1], -q[2], q[3]}, t[4], r[4];
	qmul(q, p, t);
	qmul(t, c, r);
	o[0] = r[0], o[1] = r[1], o[2] = r[2];
}

/* The raw head pose (libossdk's tracking space) at t_ns; false if q1trackd has none. */
static int head_at(int64_t t_ns, float *q, float *p)
{
	const struct q1track_shm *m = head_map();
	if (!m || m->magic != Q1TRACK_MAGIC)
		return 0;
	struct q1track_pose h;
	float rq[4], rp[3];
	int ok = 0;
	for (int tries = 0; tries < 4 && !ok; tries++) {
		uint32_t s = __atomic_load_n(&m->seq, __ATOMIC_ACQUIRE);
		if (s & 1)
			continue;
		memcpy(&h, (const void *)&m->head, sizeof(h));
		memcpy(rq, (const void *)m->room_orientation, sizeof(rq));
		memcpy(rp, (const void *)m->room_position, sizeof(rp));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		ok = __atomic_load_n(&m->seq, __ATOMIC_RELAXED) == s;
	}
	if (!ok || !h.valid)
		return 0;
	/* q1trackd publishes T_room * pose (q1room.h room_apply): back to the raw pose, velocities included */
	float n = rq[0] * rq[0] + rq[1] * rq[1] + rq[2] * rq[2] + rq[3] * rq[3];
	if (n > 0.5f) {
		float ci[4] = {-rq[0], -rq[1], -rq[2], rq[3]}, d[3] = {h.position[0] - rp[0], h.position[1] - rp[1],
		                                                         h.position[2] - rp[2]}, t[4];
		qrot(ci, d, h.position);
		qmul(ci, h.orientation, t);
		memcpy(h.orientation, t, sizeof(t));
		qrot(ci, h.angular_velocity, d);
		memcpy(h.angular_velocity, d, sizeof(d));
		qrot(ci, h.linear_velocity, d);
		memcpy(h.linear_velocity, d, sizeof(d));
	}
	/* the pose is for predicted_ns: carried to t_ns (at most 0.1 s; the angular velocity is in tracking space) */
	float dt = (float)((t_ns - h.predicted_ns) * 1e-9);
	dt = dt > 0.1f ? 0.1f : dt < -0.1f ? -0.1f : dt;
	float w[3] = {h.angular_velocity[0] * dt, h.angular_velocity[1] * dt, h.angular_velocity[2] * dt};
	float a = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]), s = a > 1e-9f ? sinf(a / 2) / a : 0.5f;
	float dq[4] = {w[0] * s, w[1] * s, w[2] * s, cosf(a / 2)};
	qmul(dq, h.orientation, q);
	for (int k = 0; k < 3; k++)
		p[k] = h.position[k] + h.linear_velocity[k] * dt;
	return 1;
}

static struct headrec head_record(int64_t t_ns)
{
	struct headrec r;
	memset(&r, 0, sizeof(r));
	r.t_ns = -1;
	r.q[3] = r.q2[3] = 1;
	if (t_ns >= 0 && head_at(t_ns, r.q, r.p)) {
		r.kind = 1;
		r.t_ns = t_ns;
		memcpy(r.q2, r.q, sizeof(r.q));
		memcpy(r.p2, r.p, sizeof(r.p));
	}
	return r;
}

/* The frames' times are in the tracking clock (v3 ImageData +40, seconds since trackingservice's cameras started); the
 * same exposure's CLOCK_MONOTONIC time is at +48 (read 2026-12-08: +40 33.3 s, +48 and now 27 ms apart in monotonic
 * time). The engine computes the same offset (its g_clockOffset). Kept from every frame set (c_consume). */
static int64_t head_clock_offset; /* monotonic - tracking, ns; 0 = not known yet */

static unsigned long head_asked, head_given;

/* --- The Quest 1 engine's own headset poses (2026-12-08) ---
 * Worn, the v72 hands moved with the head. The pose above is libossdk's head, carried to the exposure from q1trackd's
 * last read, with an identity "static transform"; the Quest 1's hand engine instead asks its head tracker's data object
 * (coretech::InsideOutTrackingEngine::InternalDataAccessImpl, [IOT+608]) for the headset at the exposure and applies a
 * fixed transform from the cameras' calibration ([IOT+368..424)), in function 0xa4f334 of the Quest 1 engine
 * (read 2026-12-08: (provider, double seconds) -> float quaternion x y z w at +0, position in mm at +16, a valid byte
 * at +32; the time is the frames' own, v3 ImageData +40, the clock the v72 engine asks in). That function is called
 * here, so the v72 hand tracker gets the very pose the Quest 1's would, and the identity transform. Everything is
 * checked against the Quest 1 engine of the system image (vtables, the function's first instructions) before use.
 * Bench, 2026-12-08: 1,000 of 1,000 asked times given; the result equals libossdk's head at the same time (so the
 * frames are the same, the fixed transform is the identity on this headset); what changes is the time: the pose
 * comes from the head tracker's history at the exposure, not carried there from q1trackd's last read. */
#define Q1_FN_HEADPOSE 0xa4f334
#define Q1_VT_IOT 0x182db18       /* coretech::InsideOutDefaultTracking, address point */
#define Q1_VT_IOTDATA 0x182eb00   /* InsideOutTrackingEngine::InternalDataAccessImpl (slot +16 latest, +24 at, +40 T) */
#define Q1_IOT_DATA 608

struct q1headres {
	float q[4];
	float p[3]; /* mm */
	float pad;
	uint8_t valid;
	uint8_t tail[95]; /* room for anything more the function writes */
};
struct q1rec {
	uint32_t kind, status;
	int64_t t_ns; /* < 0: none */
	double q[4], p[3];
	uint8_t tail[200];
};
typedef struct q1headres (*q1headpose_fn)(void *provider, double seconds);
typedef struct q1rec (*q1latest_fn)(void *provider);

static uintptr_t q1_base;
static void *q1_prov;
static q1headpose_fn q1_headpose;
static void *q1_caps[32];
static int q1_ncaps;

static void q1head_note_cap(void *cap) /* every capability the Quest 1 engine gives trackingservice */
{
	if (cap && q1_ncaps < 32)
		q1_caps[q1_ncaps++] = cap;
}

/* reads 8 bytes at p if they are mapped (a write from them into a pipe fails with EFAULT otherwise) */
static int safe_read(const void *p, uintptr_t *out)
{
	static int fd[2] = {-1, -1};
	if (fd[0] < 0 && pipe(fd) != 0)
		return 0;
	if (((uintptr_t)p & 7) || (uintptr_t)p < 0x10000 || write(fd[1], p, 8) != 8)
		return 0;
	return read(fd[0], out, 8) == 8;
}

/* The Quest 1 engine's InsideOutDefaultTracking: in a capability object it gave out, or one pointer further. */
static void *q1_find_iot(void)
{
	const uintptr_t want = q1_base + Q1_VT_IOT;
	for (int c = 0; c < q1_ncaps; c++) {
		const uintptr_t *o = q1_caps[c];
		for (int i = 0; i < 64; i++) {
			uintptr_t p, v;
			if (!safe_read(o + i, &p))
				break;
			if (!safe_read((void *)p, &v))
				continue;
			if (v == want)
				return (void *)p;
			for (int j = 0; j < 64; j++) {
				uintptr_t pp, vv;
				if (!safe_read((const uintptr_t *)p + j, &pp))
					break;
				if (safe_read((void *)pp, &vv) && vv == want)
					return (void *)pp;
			}
		}
	}
	return NULL;
}

static int q1_source_init(void)
{
	if (q1_prov)
		return 1;
	Dl_info di;
	void *sym = q1e.lib ? dlsym(q1e.lib, "capabilityRegistryCreate") : NULL;
	if (!sym || !dladdr(sym, &di))
		return 0;
	q1_base = (uintptr_t)di.dli_fbase;
	const uint32_t *fn = (const uint32_t *)(q1_base + Q1_FN_HEADPOSE);
	const uintptr_t *vt = (const uintptr_t *)(q1_base + Q1_VT_IOTDATA);
	if (fn[0] != 0xd10503ffu || fn[1] != 0xf90083fdu || fn[6] != 0xaa0803f3u || vt[2] != q1_base + 0x5c5d28 ||
	    vt[3] != q1_base + 0x5c5fdc || vt[5] != q1_base + 0x5c6724) {
		fprintf(stderr, "q1engines: v72 hands: head pose: the Quest 1 engine is not the one read\n");
		return 0;
	}
	static int fails;
	char *iot = q1_find_iot();
	uintptr_t prov = 0, pv = 0, back = 0;
	if (!iot || !safe_read(iot + Q1_IOT_DATA, &prov) || !safe_read((void *)prov, &pv) ||
	    !safe_read((char *)prov + 8, &back) || pv != q1_base + Q1_VT_IOTDATA || back != (uintptr_t)iot) {
		if (fails++ == 0)
			fprintf(stderr, "q1engines: v72 hands: head pose: the Quest 1's head data not found (head tracker %p, %d "
			        "capabilities seen)\n", (void *)iot, q1_ncaps);
		return 0;
	}
	q1_headpose = (q1headpose_fn)(void *)fn;
	__atomic_store_n(&q1_prov, (void *)prov, __ATOMIC_RELEASE);
	fprintf(stderr, "q1engines: v72 hands: head pose: the Quest 1 engine's own headset poses\n");
	return 1;
}

/* the Quest 1 hand tracker's headset at t (its frames' clock, ns), as a v72 record */
static struct headrec q1_record(int64_t t_ns)
{
	struct headrec r;
	memset(&r, 0, sizeof(r));
	r.t_ns = -1;
	r.q[3] = r.q2[3] = 1;
	struct q1headres o;
	memset(&o, 0, sizeof(o));
	o = q1_headpose(q1_prov, t_ns * 1e-9);
	if (o.valid) {
		r.kind = 1;
		r.t_ns = t_ns;
		memcpy(r.q, o.q, sizeof(r.q));
		for (int k = 0; k < 3; k++)
			r.p[k] = o.p[k] * 0.001f;
		memcpy(r.q2, r.q, sizeof(r.q));
		memcpy(r.p2, r.p, sizeof(r.p));
	}
	return r;
}

/* +40: the headset at t_ns */
static struct headrec iotdata_at(void *self, int64_t t_ns)
{
	int64_t off = __atomic_load_n(&head_clock_offset, __ATOMIC_RELAXED);
	struct headrec r;
	if (!q1_prov && head_asked % 300 == 0) /* the head tracker's capability may come after the hands' start */
		q1_source_init();
	if (__atomic_load_n(&q1_prov, __ATOMIC_ACQUIRE)) {
		r = q1_record(t_ns);
	} else {
		r = head_record(off ? t_ns + off : -1);
		if (r.t_ns >= 0)
			r.t_ns = t_ns; /* in the asker's clock */
	}
	unsigned long n = ++head_asked;
	head_given += r.t_ns >= 0;
	if (n == 1 || n % 1000 == 0) {
		struct timespec mono;
		clock_gettime(CLOCK_MONOTONIC, &mono);
		fprintf(stderr, "q1engines: v72 hands: head pose asked %lu times, given %lu; frame time %.3f s, monotonic now "
		        "%.3f s, head %.3f %.3f %.3f\n", n, head_given, t_ns * 1e-9, mono.tv_sec + mono.tv_nsec * 1e-9, r.p[0],
		        r.p[1], r.p[2]);
		if (q1_prov && off) { /* against libossdk's head at the same time: the two frames' offset */
			struct headrec o = head_record(t_ns + off);
			fprintf(stderr, "q1engines: v72 hands: Quest 1 engine's headset q %.3f %.3f %.3f %.3f p %.3f %.3f %.3f, "
			        "libossdk's head q %.3f %.3f %.3f %.3f p %.3f %.3f %.3f\n", r.q[0], r.q[1], r.q[2], r.q[3], r.p[0],
			        r.p[1], r.p[2], o.q[0], o.q[1], o.q[2], o.q[3], o.p[0], o.p[1], o.p[2]);
		}
	}
	return r;
}

/* +16: the latest headset state */
static struct headrec iotdata_latest(void *self)
{
	struct timespec mono;
	clock_gettime(CLOCK_MONOTONIC, &mono);
	int64_t off = __atomic_load_n(&head_clock_offset, __ATOMIC_RELAXED), now = mono.tv_sec * 1000000000LL + mono.tv_nsec;
	void *prov = __atomic_load_n(&q1_prov, __ATOMIC_ACQUIRE);
	if (prov) { /* the Quest 1 head tracker's latest, at its own time */
		struct q1rec l;
		memset(&l, 0, sizeof(l));
		l = (*(q1latest_fn *)(*(char **)prov + 16))(prov);
		if (l.t_ns < 0) {
			struct headrec r;
			memset(&r, 0, sizeof(r));
			r.t_ns = -1;
			r.q[3] = r.q2[3] = 1;
			return r;
		}
		return q1_record(l.t_ns);
	}
	struct headrec r = head_record(off ? now : -1);
	if (r.t_ns >= 0)
		r.t_ns = now - off;
	return r;
}

/* +88: the fixed transform, identity */
static struct statictf iotdata_static(void *self)
{
	struct statictf t = {{0, 0, 0, 1, 0, 0, 0}};
	return t;
}

static void *iotdata_vt[2 + V72_IOTDATA_SLOTS];

static int vt_is(void *obj, uintptr_t base, uintptr_t off)
{
	uintptr_t v = *(uintptr_t *)obj;
	return v == base + off || v == base + off + 16;
}

/* Gives the v72 hand tracker's head-data object our three methods; the State v4 interface is +8 of the object that
 * holds the hand tracker (+112 there: the hand engine, seen at run time 2026-12-08). False if anything is not
 * what the v72 engine of 2026-12-08 has (nothing is changed then). */
static int head_hook(void *state4)
{
	Dl_info di;
	if (!dladdr((void *)v72e.create2, &di))
		return 0;
	uintptr_t base = (uintptr_t)di.dli_fbase;
	char *obj = (char *)state4 - 8;
	char *engine = *(char **)(obj + 112); /* (+120 is the engine's frame consumer, engine + 0x20) */
	if (!engine || !vt_is(engine, base, V72_VT_HTENGINE)) {
		fprintf(stderr, "q1engines: v72 hands: head pose: the hand engine is not where it was read (%p, vtable +0x%lx)"
		        "\n", engine, engine ? (unsigned long)(*(uintptr_t *)engine - base) : 0UL);
		return 0;
	}
	char *iot = *(char **)(engine + 1376);
	if (!iot || !vt_is(iot, base, V72_VT_IOT)) {
		say("v72 hands: head pose: no head tracker object%s%d", "", 0);
		return 0;
	}
	void **data = *(void ***)(iot + 616);
	if (!data || !vt_is(data, base, V72_VT_IOTDATA)) {
		say("v72 hands: head pose: no head data object%s%d", "", 0);
		return 0;
	}
	void **vt = *(void ***)data;
	if (vt == &iotdata_vt[2])
		return 1;
	memcpy(iotdata_vt, vt - 2, sizeof(iotdata_vt));
	iotdata_vt[2 + 16 / 8] = (void *)iotdata_latest;
	iotdata_vt[2 + 40 / 8] = (void *)iotdata_at;
	iotdata_vt[2 + 88 / 8] = (void *)iotdata_static;
	__atomic_store_n((void ***)data, &iotdata_vt[2], __ATOMIC_RELEASE);
	if (!q1_source_init())
		fprintf(stderr, "q1engines: v72 hands: head pose: given from q1trackd (libossdk's head)\n");
	return 1;
}
