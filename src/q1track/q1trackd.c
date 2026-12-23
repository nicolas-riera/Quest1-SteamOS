// SPDX-License-Identifier: MIT
/*
 * q1trackd: Meta's Quest 1 tracking (trackingservice, "Path M" in docs/tracking-6dof.md) for
 * glibc programs. A bionic executable that loads Meta's libossdk.oculus.so from the read-only
 * system_a mount and publishes the head pose (and later the controllers) in shared memory
 * (q1track_shm.h), where Monado's quest1 driver reads it.
 *
 * Why a separate bionic process: libossdk pulls in libandroid_runtime, libgui, libEGL and the
 * runtime APEX (linker namespaces from /system/etc/ld.config.29.txt), which libhybris inside
 * Monado cannot load safely. Run it as root (vrfocusserver grants uid 0 background head and input
 * tracking focus) with the tracking stack's property area (ro.vndk.version=29) bound over
 * /dev/__properties__, from a /data/local/tmp path (the linker's [unrestricted] section), as
 * holo-android-tracking's android-q1trackd unit does.
 *
 * Usage: q1trackd print [seconds] [hz]   print head poses (default 10 s at 10 Hz)
 *        q1trackd serve [hz]             publish poses in Q1TRACK_SHM_PATH (default 500 Hz)
 *
 * Built without the NDK: plain C with the glibc headers, linked against the device's bionic
 * libc/libdl (see build.sh); only types whose layout is the same in both libcs are used (no
 * errno, no struct sigaction, no stdio FILE internals).
 *
 * libossdk ABI (docs/tracking-ipc.md §2.4, this system build): createHeadTracker(8) returns an
 * IHeadTracker v8; vtable[0] getState(const Timestamp&) returns Optional<RigidBodyTrackingData v5>
 * through x8 (has_value at +0xA0), vtable[1] getIpd() returns Optional<float> packed in x0.
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "q1track_shm.h"
#include "q1_stick.h"
#include "q1room.h"
#include "q1settle.h"

/* ---- bionic process start (crtbegin_dynamic without the NDK) ---- */
struct structors {
	void (**preinit_array)(void);
	void (**init_array)(void);
	void (**fini_array)(void);
};
extern void __libc_init(void *raw_args, void (*onexit)(void), int (*slingshot)(int, char **, char **),
			const struct structors *structors) __attribute__((noreturn));
int main(int argc, char **argv);
static int main3(int argc, char **argv, char **envp) { return main(argc, argv); }
static const struct structors no_structors; /* the linker runs .init_array; no .fini_array */
__attribute__((used)) static void start_c(void *raw_args) { __libc_init(raw_args, NULL, main3, &no_structors); }
__asm__(".text\n.global _start\n.type _start, %function\n_start:\n\tmov x0, sp\n\tb start_c\n");

/* ---- libossdk ---- */
struct head_state { /* Optional<RigidBodyTrackingData v5>, over-allocated */
	_Alignas(16) uint8_t b[0x100];
};
typedef struct head_state (*head_get_state_fn)(void *self, const int64_t *t);
typedef uint64_t (*head_get_ipd_fn)(void *self);

/* controllers (docs/tracking-ipc.md 2.4 and 3.3-3.4): InputHub v1, Controllers v6, ControllerInput v1, Haptics v1 */
struct big_state { _Alignas(16) uint8_t b[0x100]; };
struct dev_array { void *data; uint64_t count; uint8_t rest[48]; };
typedef struct big_state (*ctrl_get_state_fn)(void *self, uint64_t id, int64_t t);
typedef struct big_state (*cin_get_buttons_fn)(void *self, uint64_t id);
typedef uint64_t (*cin_get_touchpad_fn)(void *self, uint64_t id);
typedef uint64_t (*hub_changed_fn)(void *self, uint64_t *token);
typedef struct dev_array (*hub_enum_fn)(void *self);
typedef uint16_t (*hub_battery_fn)(void *self, uint64_t id); /* Optional<uint8_t> percent: byte 1 = has_value */
typedef uint64_t (*haptic_simple_fn)(void *self, uint64_t id, float amp);
static void *hub, *ctrls, *cinput, *haptics;

static void *head; /* IHeadTracker v8 */
static void *mapmgr; /* MapManager v13: slot 17 getAnchorStates(AnchorStates *out, uint64_t *seq) */

/* anchor states of the engine, refreshed from shared memory (no binder); returns 1 when new data came */
static int read_engine_state(struct eng_state *st)
{
	static _Alignas(16) uint8_t buf[4096];
	static uint64_t seq;
	if (!mapmgr)
		return 0;
	int (*fn)(void *, void *, uint64_t *) = (int (*)(void *, void *, uint64_t *))(*(void ***)mapmgr)[17];
	if (!fn(mapmgr, buf, &seq))
		return 0;
	parse_anchor_states(buf, st);
	return st->ok;
}
/* one line to the map log shared with fakelogd and q1anchord (wall-clock time; outlives the boot) */
static void maplog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void maplog(const char *fmt, ...)
{
	char msg[400], stamp[32];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	/* local time as the other writers of the file use: bionic has no time zone here, q1anchord writes the offset */
	time_t now = time(NULL);
	char off[16] = {0};
	FILE *o = fopen("/run/q1track/utc-offset", "r");
	if (o) {
		if (!fgets(off, sizeof(off), o))
			off[0] = 0;
		fclose(o);
	}
	now += atol(off);
	struct tm tm;
	strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", gmtime_r(&now, &tm));
	fprintf(stderr, "%s\n", msg);
	FILE *f = fopen("/var/log/quest1-map.log", "a");
	if (f) {
		fprintf(f, "%s %s\n", stamp, msg);
		fclose(f);
	}
}

static volatile sig_atomic_t stop;

static void on_signal(int s) { stop = 1; }

static int64_t now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void sleep_until(int64_t t)
{
	struct timespec ts = {t / 1000000000, t % 1000000000};
	clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
}

static int load_ossdk(void)
{
	void *lib = dlopen("libossdk.oculus.so", RTLD_NOW);
	if (!lib) {
		fprintf(stderr, "q1trackd: dlopen libossdk.oculus.so: %s\n", dlerror());
		return -1;
	}
	/* binder threads, for the trackingservice/vrfocus callbacks (the CLI starts them too) */
	void *ndk = dlopen("libbinder_ndk.so", RTLD_NOW);
	void (*start_pool)(void) = ndk ? (void (*)(void))dlsym(ndk, "ABinderProcess_startThreadPool") : NULL;
	if (start_pool)
		start_pool();
	else
		fprintf(stderr, "q1trackd: no ABinderProcess_startThreadPool\n");

	void *(*create_head)(long) = (void *(*)(long))dlsym(lib, "createHeadTracker");
	if (!create_head || !(head = create_head(8))) {
		fprintf(stderr, "q1trackd: createHeadTracker(8) failed\n");
		return -1;
	}
	/* controllers are optional: head tracking keeps working without them */
	void *(*create)(long);
	if ((create = (void *(*)(long))dlsym(lib, "createInputHub")))
		hub = create(1);
	if ((create = (void *(*)(long))dlsym(lib, "createControllers")))
		ctrls = create(6);
	if ((create = (void *(*)(long))dlsym(lib, "createControllerInput")))
		cinput = create(1);
	if ((create = (void *(*)(long))dlsym(lib, "createHaptics")))
		haptics = create(1);
	if ((create = (void *(*)(long))dlsym(lib, "createMapManager")))
		mapmgr = create(13);
	fprintf(stderr, "q1trackd: map manager %p\n", mapmgr);
	fprintf(stderr, "q1trackd: hub %p controllers %p input %p haptics %p\n", hub, ctrls, cinput, haptics);
	return 0;
}

static void get_head(int64_t t, struct q1track_pose *out)
{
	void **vt = *(void ***)head;
	struct head_state s;
	memset(&s, 0, sizeof(s));
	s = ((head_get_state_fn)vt[0])(head, &t);
	memset(out, 0, sizeof(*out));
	if (!s.b[0xA0] || !s.b[0x00])
		return;
	out->valid = 1;
	memcpy(&out->status, s.b + 0x04, 4);
	memcpy(out->orientation, s.b + 0x10, 16);
	memcpy(out->position, s.b + 0x20, 12);
	memcpy(out->angular_velocity, s.b + 0x2c, 12);
	memcpy(out->linear_velocity, s.b + 0x38, 12);
	memcpy(out->angular_acceleration, s.b + 0x44, 12);
	memcpy(out->linear_acceleration, s.b + 0x50, 12);
	memcpy(&out->sample_ns, s.b + 0x60, 8);
	memcpy(&out->predicted_ns, s.b + 0x68, 8);
}

static float get_ipd(void)
{
	void **vt = *(void ***)head;
	uint64_t r = ((head_get_ipd_fn)vt[1])(head);
	float ipd;
	uint32_t bits = (uint32_t)r;
	memcpy(&ipd, &bits, 4);
	return (r >> 32) & 0xff ? ipd : 0.0f;
}


/* ---- controllers ---- */
#define MAXDEV 4
static struct { uint64_t id; uint32_t type, hand; float battery; } devs[MAXDEV];
static int ndevs;

static void refresh_devices(int force)
{
	static uint64_t token;
	if (!hub)
		return;
	void **vt = *(void ***)hub;
	if (!((hub_changed_fn)vt[0])(hub, &token) && !force)
		return;
	struct dev_array a = ((hub_enum_fn)vt[1])(hub);
	ndevs = 0;
	for (uint64_t i = 0; a.data && i < a.count && ndevs < MAXDEV; i++) {
		const uint8_t *e = (const uint8_t *)a.data + i * 0xB8;
		memcpy(&devs[ndevs].id, e, 8);
		memcpy(&devs[ndevs].type, e + 0x08, 4);
		memcpy(&devs[ndevs].hand, e + 0x10, 4);
		devs[ndevs].battery = -1.0f;
		fprintf(stderr, "q1trackd: device %016llx type %u handedness %u\n", (unsigned long long)devs[ndevs].id,
			devs[ndevs].type, devs[ndevs].hand);
		ndevs++;
	}
}

/* battery level, 0..1 or -1: IInputHub v1 vtable[5] (trackinginterface_cli calls it through the v2
 * interface, vtable[2]; v1 [2] and [3] are the destructors) */
static void refresh_batteries(void)
{
	void **vt = *(void ***)hub;
	for (int i = 0; i < ndevs; i++) {
		uint16_t b = ((hub_battery_fn)vt[5])(hub, devs[i].id);
		devs[i].battery = b >> 8 && (b & 0xff) <= 100 ? (b & 0xff) / 100.0f : -1.0f;
	}
	/* that level stays 100 % here (in Android Meta's Java services forward the real one to
	 * trackingservice): the sensors HAL's, which fakelogd reads from its log, wins */
	FILE *f = fopen("/run/q1track/ctlbattery", "r");
	if (!f)
		return;
	char line[64];
	while (fgets(line, sizeof(line), f)) { /* "<8 hex> <percent>"; no scanf: glibc headers, bionic libc */
		char *end;
		long pct = strtol(line + 8, &end, 10);
		if (line[8] != ' ' || end == line + 9 || pct < 0 || pct > 100)
			continue;
		for (int i = 0; i < ndevs; i++) {
			char want[9];
			snprintf(want, sizeof(want), "%08x", (unsigned)(devs[i].id >> 32));
			if (!strncmp(line, want, 8))
				devs[i].battery = pct / 100.0f;
		}
	}
	fclose(f);
}

/* handedness enum value of the left / right controller (printed at device discovery) */
static uint32_t HAND_LEFT = 1, HAND_RIGHT = 2;

static void get_ctrl_pose(uint64_t id, int64_t t, struct q1track_pose *out)
{
	void **vt = *(void ***)ctrls;
	struct big_state s;
	memset(&s, 0, sizeof(s));
	s = ((ctrl_get_state_fn)vt[0])(ctrls, id, t);
	memset(out, 0, sizeof(*out));
	if (!s.b[0x98] || !s.b[0x00])
		return;
	out->valid = 1;
	memcpy(&out->status, s.b + 0x04, 4);
	memcpy(out->orientation, s.b + 0x10, 16);
	memcpy(out->position, s.b + 0x20, 12);
	memcpy(out->angular_velocity, s.b + 0x2c, 12);
	memcpy(out->linear_velocity, s.b + 0x38, 12);
	memcpy(out->angular_acceleration, s.b + 0x44, 12);
	memcpy(out->linear_acceleration, s.b + 0x50, 12);
	memcpy(&out->sample_ns, s.b + 0x60, 8);
	memcpy(&out->predicted_ns, s.b + 0x68, 8);
}

static void get_ctrl(uint64_t id, int64_t t, struct q1track_controller *c)
{
	memset(c, 0, sizeof(*c));
	c->id = id;
	c->battery = -1.0f;
	get_ctrl_pose(id, t, &c->pose);
	c->connected = c->pose.valid;
	if (!cinput)
		return;
	void **vt = *(void ***)cinput;
	struct big_state s;
	memset(&s, 0, sizeof(s));
	s = ((cin_get_buttons_fn)vt[1])(cinput, id);
	if (!s.b[0x98])
		return;
	c->connected = 1;
	for (int k = 0; k < 18; k++)
		if (s.b[k * 8] & 1)
			c->buttons |= 1u << k;
	memcpy(&c->trigger, s.b + 0x90, 4);
	memcpy(&c->grip, s.b + 0x94, 4);
	/* The stick's position, whether or not the thumb is sensed on it (byte 0, ts_touch), as Meta's own
	 * trackinginterface_cli reads it: at rest it reads the exact centre (32767 of 65535). Taken only while
	 * the thumb was sensed, the stick fell back to 0 on both axes for 4-42 ms at a time, 73 times in 3
	 * minutes of walking in VRChat with the stick held forward (user: "the sticks jump", 2026-11-17). A
	 * reading the controller does not give (byte 6, has_value) keeps the last position up to 100 ms. */
	static struct q1_stick sticks[2];
	struct q1_stick *last = q1_stick_of(sticks, id);
	uint64_t tp = ((cin_get_touchpad_fn)vt[2])(cinput, id);
	static int maxx, maxy;
	if (((tp >> 48) & 0xff) != 0 && !maxx) {
		struct big_state pr;
		memset(&pr, 0, sizeof(pr));
		pr = ((cin_get_buttons_fn)vt[0])(cinput, id);
		if (pr.b[0x14]) {
			memcpy(&maxx, pr.b, 4);
			memcpy(&maxy, pr.b + 4, 4);
		}
	}
	if (((tp >> 48) & 0xff) != 0 && maxx > 0 && maxy > 0) { /* byte 6 = has_value */
		uint16_t x = (uint16_t)(tp >> 16), y = (uint16_t)(tp >> 32);
		last->x = c->stick_x = ((float)x / maxx - 0.5f) * 2.0f;
		last->y = c->stick_y = ((float)y / maxy - 0.5f) * -2.0f;
		last->t = t;
	} else if (t - last->t <= 100000000LL) {
		c->stick_x = last->x;
		c->stick_y = last->y;
	}
}

/* libossdk keeps a controller that lost power (battery out, asleep) with its last buttons, only its
 * pose turns invalid; and a controller its cameras have not seen yet has a pose without a tracked
 * position. Present = a pose (gaps up to 0.3 s), since a tracked position: SteamVR then shows a
 * powered-off controller as off, and one not seen yet as searching (user, 2026-11-02). */
static void liveness(int slot, int64_t t, struct q1track_controller *c)
{
	static int64_t last_valid[2];
	static int seen[2];
	static uint64_t id[2];
	if (id[slot] != c->id) /* another controller for the hand: what was seen was not this one */
		id[slot] = c->id, seen[slot] = 0;
	if (c->pose.valid) {
		last_valid[slot] = t;
		if (c->pose.status & Q1TRACK_POS_TRACKED)
			seen[slot] = 1;
	} else if (t - last_valid[slot] > 300000000LL) {
		seen[slot] = 0;
	}
	c->connected = seen[slot] && t - last_valid[slot] <= 300000000LL;
	if (!c->connected) {
		c->buttons = 0;
		c->trigger = c->grip = c->stick_x = c->stick_y = 0.0f;
	}
}

static void send_haptics(struct q1track_shm *m, int64_t now)
{
	static uint32_t last_seq[2];
	static int64_t last_sent[2];
	if (!haptics)
		return;
	for (int i = 0; i < 2; i++) {
		if (!m->controller[i].id)
			continue;
		int active = m->haptic_until_ns[i] > now && m->haptic_amplitude[i] > 0.0f;
		if (m->haptic_seq[i] != last_seq[i] || (active && now - last_sent[i] > 40000000LL) ||
		    (!active && last_sent[i] && now - last_sent[i] > 60000000LL)) {
			float a = active ? m->haptic_amplitude[i] : 0.0f;
			void **vt = *(void ***)haptics;
			((haptic_simple_fn)vt[0])(haptics, m->controller[i].id, a);
			last_seq[i] = m->haptic_seq[i];
			last_sent[i] = active ? now : 0;
		}
	}
}

static int do_ctl(double seconds, double hz)
{
	int64_t t0 = now_ns(), next = t0;
	refresh_devices(1);
	while (!stop && now_ns() - t0 < (int64_t)(seconds * 1e9)) {
		int64_t t = now_ns();
		refresh_devices(0);
		for (int i = 0; i < ndevs; i++) {
			struct q1track_controller c;
			get_ctrl(devs[i].id, t, &c);
			printf("%.2f %016llx hand %u conn %d status %x pos [%.3f %.3f %.3f] btn %05x trig %.2f grip %.2f "
			       "stick [%.2f %.2f]\n",
			       (t - t0) / 1e9, (unsigned long long)c.id, devs[i].hand, c.connected, c.pose.status,
			       c.pose.position[0], c.pose.position[1], c.pose.position[2], c.buttons, c.trigger, c.grip,
			       c.stick_x, c.stick_y);
		}
		next += (int64_t)(1e9 / hz);
		sleep_until(next);
	}
	return 0;
}

static int do_print(double seconds, double hz)
{
	int64_t t0 = now_ns(), next = t0;
	printf("ipd %.4f\n", get_ipd());
	while (!stop && now_ns() - t0 < (int64_t)(seconds * 1e9)) {
		struct q1track_pose p;
		int64_t t = now_ns();
		get_head(t, &p);
		if (!p.valid)
			printf("%.3f no head pose\n", (t - t0) / 1e9);
		else
			printf("%.3f status %x%s%s pos [%.4f %.4f %.4f] rot [%.4f %.4f %.4f %.4f] angvel [%.3f %.3f %.3f] "
			       "age %.1f ms\n",
			       (t - t0) / 1e9, p.status, p.status & Q1TRACK_POS_TRACKED ? " 6dof" : "",
			       p.status & Q1TRACK_ORI_TRACKED ? " ori" : "", p.position[0], p.position[1], p.position[2],
			       p.orientation[0], p.orientation[1], p.orientation[2], p.orientation[3],
			       p.angular_velocity[0], p.angular_velocity[1], p.angular_velocity[2],
			       (t - p.sample_ns) / 1e6);
		fflush(stdout);
		next += (int64_t)(1e9 / hz);
		sleep_until(next);
	}
	return 0;
}

/* anchors: prints what the engine says about its anchors (handles and poses only, never uuids), for measurements */
static int do_anchors(double seconds, double hz)
{
	struct eng_state st;
	struct room room;
	room_load(&room);
	uint8_t w[1][16];
	room.have_world = uuids_read(WORLD_UUID, w, 1) == 1;
	if (room.have_world)
		memcpy(room.world, w[0], 16);
	int64_t t0 = now_ns(), next = t0;
	memset(&st, 0, sizeof(st));
	while (!stop && now_ns() - t0 < (int64_t)(seconds * 1e9)) {
		struct q1track_pose p;
		get_head(now_ns(), &p);
		read_engine_state(&st);
		/* all in E, the frame of the head poses (q1room.h): "w" marks the saved map's world anchor, "r" a reference */
		printf("%.1f head [%.3f %.3f %.3f] status %x submaps %llu reloc %d", (now_ns() - t0) / 1e9, p.position[0],
		       p.position[1], p.position[2], p.status, (unsigned long long)st.nsub, st.reloc);
		for (int i = 0; i < AS_MAXANCH; i++) {
			if (st.a[i].handle == -1)
				continue;
			const struct pose7 *a = &st.a[i].odo;
			printf(" | a%lld%s%s %s p [%.3f %.3f %.3f] q [%.3f %.3f %.3f %.3f]", (long long)st.a[i].handle,
			       room.have_world && !memcmp(st.a[i].uuid, room.world, 16) ? "w" : "",
			       room_ref_find(&room, st.a[i].uuid) ? "r" : "", st.a[i].located ? "loc" : "unloc", a->p[0],
			       a->p[1], a->p[2], a->q[0], a->q[1], a->q[2], a->q[3]);
		}
		putchar('\n');
		fflush(stdout);
		next += (int64_t)(1e9 / hz);
		sleep_until(next);
	}
	return 0;
}

static int do_serve(double hz)
{
	mkdir("/run/q1track", 0755);
	int fd = open(Q1TRACK_SHM_PATH ".tmp", O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0 || ftruncate(fd, sizeof(struct q1track_shm)) < 0) {
		fprintf(stderr, "q1trackd: cannot create %s\n", Q1TRACK_SHM_PATH);
		return 1;
	}
	struct q1track_shm *m = mmap(NULL, sizeof(*m), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (m == MAP_FAILED) {
		fprintf(stderr, "q1trackd: mmap failed\n");
		return 1;
	}
	m->magic = Q1TRACK_MAGIC;
	m->version = Q1TRACK_VERSION;
	m->writer_pid = (uint32_t)getpid();
	rename(Q1TRACK_SHM_PATH ".tmp", Q1TRACK_SHM_PATH);
	fprintf(stderr, "q1trackd: publishing at %.0f Hz in %s\n", hz, Q1TRACK_SHM_PATH);

	/* Real-time (this thread only; libossdk's binder threads stay normal): as a normal thread under Steam's
	 * load (load average ~10) the 2 ms period stretched up to 28 ms (36 gaps over 8 ms a minute, 2026-11-09)
	 * and Monado's warp extrapolated the head that much further: the image trembled. Above Meta's own
	 * tracking threads (FIFO 48-51) and SteamVR's (50 at most), as Monado's thread that reads this memory. */
	struct sched_param sp = {.sched_priority = 52};
	if (sched_setscheduler(0, SCHED_FIFO, &sp) != 0)
		fprintf(stderr, "q1trackd: SCHED_FIFO 52 refused\n");
	int64_t next = now_ns(), last_log = 0, last_ipd = 0, last_dev = 0, last_battery = 0, last_room = 0, last_world = 0;
	int64_t last_maplog = 0, last_jump = 0;
	uint64_t valid = 0, n = 0;
	static struct room room;
	static struct eng_state est;
	room_load(&room);
	{
		uint8_t w[1][16];
		if (uuids_read(WORLD_UUID, w, 1) == 1) {
			memcpy(room.world, w[0], 16);
			room.have_world = 1;
		}
	}
	int room_state = 0, tracking = 0, last_target = -1, unworn = 0;
	struct settle settle = {0};
	int64_t last_worn = 0;
	fprintf(stderr, "q1trackd: room: %d reference anchors\n", room.nref);
	float ipd = 0;
	while (!stop) {
		struct q1track_pose p;
		int64_t t = now_ns();
		get_head(t, &p);
		if (t - last_world > 1000000000LL) { /* q1anchord's saved map: persisted, cleared or replaced */
			last_world = t;
			uint8_t w[1][16];
			int have = uuids_read(WORLD_UUID, w, 1) == 1;
			if (have != room.have_world || (have && memcmp(w[0], room.world, 16))) {
				room_world_changed(&room, w[0], have);
				maplog("q1trackd: room: the saved map changed (%s): references dropped", have ? "new world anchor" : "none saved");
			}
			tracking = map_tracking();
		}
		if (p.valid && room_track(&room, p.orientation, p.position, p.linear_velocity, p.angular_velocity,
					  (p.status & Q1TRACK_POS_TRACKED) != 0, t) &&
		    t - last_jump > 1000000000LL) { /* one line a second: between two submaps they come in bursts */
			last_jump = t;
			maplog("q1trackd: room: the engine's frame jumped %.0f mm %.1f deg: absorbed, the room stays (jump %d)",
			       room.jump_m * 1000, room.jump_deg, room.jumps);
		}
		if (t - last_room > 50000000LL) { /* anchors of the engine, 20 Hz */
			last_room = t;
			read_engine_state(&est);
			if (p.valid)
				room_update(&room, &est, p.position, tracking, t);
			room_state = room.target == 1 ? 1 : room.target == 2 ? 3 : 2;
			/* what moved the room, in the map log that outlives the boot: changes (at most every 5 s), else once a minute */
			if ((room.target != last_target && t - last_maplog > 5000000000LL) || t - last_maplog > 60000000000LL) {
				static const float id[4] = {0, 0, 0, 1};
				maplog("q1trackd: room: %s, %d/%d anchors, C %.0f mm %.1f deg, target %.0f mm %.2f deg away, "
				       "%d jumps absorbed, %d slides", room.target == 1 ? "anchors" : room.target == 2 ? "saved map's frame" :
				       room.carry ? "carried" : "held", room.used, room.nref,
				       sqrtf(room.c.p[0] * room.c.p[0] + room.c.p[1] * room.c.p[1] + room.c.p[2] * room.c.p[2]) * 1000,
				       q_angle_deg(room.c.q, id), room.err_m * 1000, room.err_deg, room.jumps, room.slides);
				last_target = room.target;
				last_maplog = t;
			}
		}
		if (!settle.done) {
			const int had = p.valid;
			if (!settle_ready(&settle, p.valid, room.target != 0, room.have_world || room.nref > 0, t))
				p.valid = 0; /* not yet in the room's frame: Monado shows its dark blue meanwhile */
			else if (had)
				maplog("q1trackd: head given %.1f s after its first pose (%s)", (t - settle.first_ns) * 1e-9,
				       room.target ? "the room is found" : "the room is not found");
		}
		if (p.valid) {
			float *v[4] = {p.angular_velocity, p.linear_velocity, p.angular_acceleration, p.linear_acceleration};
			room_apply(&room.c, p.orientation, p.position, v, 4);
		}
		if (t - last_ipd > 1000000000) {
			ipd = get_ipd();
			last_ipd = t;
		}
		struct q1track_controller cs[2];
		memset(cs, 0, sizeof(cs));
		if (ctrls) {
			/* (0.5 s until 2026-12-23: a controller that takes another's place came that much later) */
			if (t - last_dev > 100000000LL) {
				refresh_devices(0);
				last_dev = t;
			}
			if (hub && t - last_battery > 5000000000LL) {
				refresh_batteries();
				last_battery = t;
			}
			for (int i = 0; i < ndevs; i++) {
				int slot = devs[i].hand == HAND_LEFT ? 0 : devs[i].hand == HAND_RIGHT ? 1 : -1;
				if (slot >= 0) {
					get_ctrl(devs[i].id, t, &cs[slot]);
					if (room.have_c && cs[slot].pose.valid) {
						struct q1track_pose *cp = &cs[slot].pose;
						float *v[4] = {cp->angular_velocity, cp->linear_velocity, cp->angular_acceleration,
							       cp->linear_acceleration};
						room_apply(&room.c, cp->orientation, cp->position, v, 4);
					}
					liveness(slot, t, &cs[slot]);
					cs[slot].battery = devs[i].battery;
					cs[slot].type = devs[i].type;
				}
			}
		}
		m->seq++;
		__atomic_thread_fence(__ATOMIC_RELEASE);
		memcpy((void *)m->controller, cs, sizeof(cs));
		m->head = p;
		m->ipd = ipd;
		m->room_state = (uint32_t)room_state;
		m->room_anchors = (uint32_t)room.used;
		memcpy(m->room_orientation, room.c.q, 16);
		memcpy(m->room_position, room.c.p, 12);
		m->room_err_m = room.err_m;
		m->room_err_deg = room.err_deg;
		m->update_ns = t;
		m->updates++;
		__atomic_thread_fence(__ATOMIC_RELEASE);
		m->seq++;

		n++;
		valid += p.valid;
		if (t - last_log > 10000000000LL) {
			fprintf(stderr, "q1trackd: room state %d, %d/%d anchors, C pos [%.3f %.3f %.3f] rot [%.3f %.3f %.3f %.3f] "
				"target err %.1f mm %.2f deg, engine: %llu submaps%s\n", room_state, room.used, room.nref,
				room.c.p[0], room.c.p[1], room.c.p[2], room.c.q[0], room.c.q[1], room.c.q[2], room.c.q[3],
				room.err_m * 1000, room.err_deg, (unsigned long long)est.nsub, est.reloc ? ", relocalizing" : "");
			fprintf(stderr, "q1trackd: %llu/%llu head samples valid, status %x, pos [%.3f %.3f %.3f]\n",
				(unsigned long long)valid, (unsigned long long)n, p.status, p.position[0],
				p.position[1], p.position[2]);
			last_log = t;
			valid = n = 0;
		}
		send_haptics(m, t);
		/* Not worn (Monado keeps /tmp/quest1-unworn while the proximity sensor is uncovered; never with
		 * QUEST1_IGNORE_PROX): 50 updates a second. Nobody sees a frame then, and each update cost ~90 us of this
		 * thread and ~70 us of Monado's reader (2026-12-05: 4.4 % and 3.7 % of a core at 500 a second). The flag is
		 * looked at every 20 ms, so a put-on is back at the full rate within one slow period. room_track's jump
		 * test still holds 20 ms apart: 5 cm or 4 degrees off the motion's own course in 20 ms would take ~250 m/s2
		 * or ~350 rad/s2. */
		if (t - last_worn >= 20000000LL) {
			last_worn = t;
			unworn = access("/tmp/quest1-unworn", F_OK) == 0;
		}
		next += (int64_t)(1e9 / (unworn ? 50 : hz));
		if (next < t)
			next = t;
		sleep_until(next);
	}
	unlink(Q1TRACK_SHM_PATH);
	return 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	if (argc < 2 || (strcmp(argv[1], "print") && strcmp(argv[1], "serve") && strcmp(argv[1], "ctl") && strcmp(argv[1], "anchors"))) {
		fprintf(stderr, "usage: %s print [seconds] [hz] | ctl [seconds] [hz] | anchors [seconds] [hz] | serve [hz]\n", argv[0]);
		return 2;
	}
	if (load_ossdk() < 0)
		return 1;
	if (!strcmp(argv[1], "print"))
		return do_print(argc > 2 ? atof(argv[2]) : 10, argc > 3 ? atof(argv[3]) : 10);
	if (!strcmp(argv[1], "anchors"))
		return do_anchors(argc > 2 ? atof(argv[2]) : 10, argc > 3 ? atof(argv[3]) : 2);
	if (!strcmp(argv[1], "ctl"))
		return do_ctl(argc > 2 ? atof(argv[2]) : 10, argc > 3 ? atof(argv[3]) : 10);
	return do_serve(argc > 2 ? atof(argv[2]) : 500);
}
