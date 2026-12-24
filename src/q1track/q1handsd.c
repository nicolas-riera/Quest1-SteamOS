// SPDX-License-Identifier: MIT
/*
 * q1handsd: Meta's hand tracking (trackingservice's HandTrackingGlue, docs/hand-tracking.md) for glibc programs.
 * A bionic executable like q1trackd (same build, same environment: see src/q1track/build.sh and
 * device/holo-android-tracking.sh): it loads Meta's libossdk.oculus.so from the read-only system mount, reads the
 * hand state (IHands v6) and publishes it, with the head pose of the same instant, in Q1HANDS_SHM_PATH
 * (q1hands_shm.h), where driver_quest1 reads it. It also decides when the system tracks hands: Quest 1 has no
 * camera mux mode with hands and controllers together ("default" has the controller constellation frames,
 * "HandTracking" the hand frames), so like Meta's OS it switches the hand_tracking_enabled preference.
 *
 * Usage: q1handsd serve [hz]          publish at hz (default 90) and manage the mode (/etc/quest1-hands)
 *        q1handsd dump [seconds]      print the hand state
 *        q1handsd skeleton <out> [lib] [mesh]  write Meta's bind-pose hand skeleton and its hand mesh (needs the
 *                                     runtime's libraries and mesh resource: device/q1-vrapi-extract.sh)
 *
 * /etc/quest1-hands: "off" (default: never touch the preference), "auto" (what driver_quest1 asks for: hands while
 * the controllers lie put down),
 * "hands" (hands only).
 */
#include <dirent.h>
#include <dlfcn.h>
#include <math.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "q1hands_shm.h"
#include "q1hands_asked.h"
#include "q1hands_wake.h"
#include "../steamvr-quest1/handviz_shm.h"

/* ---- bionic process start (crtbegin_dynamic without the NDK), as in q1trackd.c ---- */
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

/* ---- libossdk (docs/tracking-ipc.md 2.4): own declarations ---- */
struct big_state { _Alignas(16) uint8_t b[0x100]; };
struct hands_state { _Alignas(16) uint8_t b[0x1000]; };
struct dev_array { void *data; uint64_t count; uint8_t rest[48]; };
typedef struct big_state (*get_state_ptr_fn)(void *self, const int64_t *t);
typedef struct hands_state (*hands_get_state_fn)(void *self, const int64_t *t);
typedef struct big_state (*cin_get_buttons_fn)(void *self, uint64_t id);
typedef uint64_t (*is_in_hand_fn)(void *self, uint64_t id);
typedef struct big_state (*ctrl_get_state_fn)(void *self, uint64_t id, int64_t t);
typedef uint64_t (*u64_fn)(void *self);
typedef uint64_t (*hub_changed_fn)(void *self, uint64_t *token);
typedef struct dev_array (*hub_enum_fn)(void *self);

static void *head, *hands, *hub, *ctrls, *cinput;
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
		fprintf(stderr, "q1handsd: dlopen libossdk.oculus.so: %s\n", dlerror());
		return -1;
	}
	void *ndk = dlopen("libbinder_ndk.so", RTLD_NOW);
	void (*start_pool)(void) = ndk ? (void (*)(void))dlsym(ndk, "ABinderProcess_startThreadPool") : NULL;
	if (start_pool)
		start_pool();
	void *(*create)(long);
	if ((create = (void *(*)(long))dlsym(lib, "createHeadTracker")))
		head = create(8);
	if ((create = (void *(*)(long))dlsym(lib, "createHands")))
		hands = create(6);
	if ((create = (void *(*)(long))dlsym(lib, "createInputHub")))
		hub = create(1);
	if ((create = (void *(*)(long))dlsym(lib, "createControllers")))
		ctrls = create(6);
	if ((create = (void *(*)(long))dlsym(lib, "createControllerInput")))
		cinput = create(1);
	fprintf(stderr, "q1handsd: head %p hands %p hub %p controllers %p input %p\n", head, hands, hub, ctrls, cinput);
	return hands ? 0 : -1;
}

/* ---- the hand state: HandTrackingPoseData v6 (docs/tracking-ipc.md 3.5), two records of 0x248 bytes ---- */
#define HAND_STRIDE 0x248

static void get_head(int64_t t, struct q1hands_shm *m)
{
	m->head_valid = 0;
	if (!head)
		return;
	void **vt = *(void ***)head;
	struct big_state s = ((get_state_ptr_fn)vt[0])(head, &t);
	if (!s.b[0xA0] || !s.b[0x00])
		return;
	m->head_valid = 1;
	memcpy(m->head_rot, s.b + 0x10, 16);
	memcpy(m->head_pos, s.b + 0x20, 12);
}

static void parse_hand(const uint8_t *h, struct q1hands_hand *o)
{
	memset(o, 0, sizeof(*o));
	o->valid = 1;
	memcpy(&o->status, h + 0x00, 4);
	memcpy(&o->sample_ns, h + 0x08, 8);
	memcpy(&o->output_ns, h + 0x10, 8);
	memcpy(o->root_rot, h + 0x18, 16);
	memcpy(o->root_pos, h + 0x28, 12);
	memcpy(o->bone_rot, h + 0x8C, sizeof(o->bone_rot));
	memcpy(o->confidence, h + 0x1C0, 20);
	memcpy(o->pinch_occlusion, h + 0x1D4, 20);
	memcpy(&o->pinch_confidence, h + 0x1E8, 4);
	memcpy(&o->version, h + 0x1F0, 4);
	int any = 0;
	for (int i = 0; i < 5; i++)
		any |= o->confidence[i] >= 0.0f;
	float n = o->root_rot[0] * o->root_rot[0] + o->root_rot[1] * o->root_rot[1] + o->root_rot[2] * o->root_rot[2] +
		  o->root_rot[3] * o->root_rot[3];
	o->tracked = any && n > 0.9f && n < 1.1f;
}

/* The v72 hands (q1engines in trackingservice, docs/hand-tracking.md 17-18) report a hand scale against another
 * reference hand than the Quest 1 engine's, whose scale goes with Meta's bind skeleton (q1handsd skeleton). Worn,
 * 2026-12-08, the same hands: 0.974 with the Quest 1 engine ("the right size", user), 1.14-1.27 with the v72 one
 * ("too big"; the v72 estimate moves between sessions, it held within each). Tuned worn on one session (v72 1.144):
 * x0.8 and x0.85 too small, x0.95 slightly too big, x0.91 (1.04) right; the next sessions (v72 1.279, then 1.272:
 * 1.16) were "slightly too big" again. No factor holds while the v72 estimate moves by 12 % between sessions, so
 * the Quest 1 engine's own estimate, once settled, is kept in HAND_SCALE_FILE and the v72 hands use it x1.07: the
 * same scale does not draw the same size with the v72 skeleton (worn: the kept 0.974 as it is "too small", the
 * 1.04 of the first session right). Without one (the Quest 1 engine never ran), the v72 estimate x0.86, which puts
 * the sessions seen (1.14-1.28) at 0.98-1.10. Whether trackingservice runs the v72 engine is read in its own
 * mappings, every 5 s. */
#define V72_SCALE 0.86f
#define V72_FROM_Q1 1.07f
#define HAND_SCALE_FILE "/var/lib/q1track/hand-scale"
static float kept_scale = -1; /* < 0: not read yet; 0: none */
static float read_kept_scale(void)
{
	if (kept_scale < 0) {
		kept_scale = 0;
		FILE *f = fopen(HAND_SCALE_FILE, "r");
		char line[32];
		if (f) { /* fgets + strtof: glibc's headers turn fscanf into __isoc99_fscanf, which bionic lacks */
			if (fgets(line, sizeof(line), f))
				kept_scale = strtof(line, NULL);
			if (!(kept_scale > 0.5f && kept_scale < 2.0f))
				kept_scale = 0;
			fclose(f);
		}
		if (kept_scale > 0)
			fprintf(stderr, "q1handsd: the Quest 1 engine's hand scale kept: %.4f\n", kept_scale);
	}
	return kept_scale;
}
static void keep_scale(float s)
{
	mkdir("/var/lib/q1track", 0755);
	FILE *f = fopen(HAND_SCALE_FILE ".new", "w");
	if (!f)
		return;
	fprintf(f, "%.4f\n", s);
	if (fclose(f) == 0 && rename(HAND_SCALE_FILE ".new", HAND_SCALE_FILE) == 0) {
		kept_scale = s;
		fprintf(stderr, "q1handsd: the Quest 1 engine's hand scale %.4f kept for the v72 engine\n", s);
	}
}
/* The little cores' clock floor while the system tracks hands (2026-12-09). Meta's tracking runs on CPUs 0-3
 * (device/holo-cpuset.sh), where the interactive governor aims at 80 % load on average and so kept them at 0.75-1.25
 * GHz: the hands, computed in bursts per camera frame, came out late. Worn, hands in view, A/B 20 s each: the v72
 * hands' samples were 75 ms old (median; p90 87) when q1handsd first saw them, 56 ms (p90 75) with the floor at 1.9
 * GHz; the user: "a lot of visible latency". Never above the cluster's current cap (Steam's performance profiles,
 * q1-steamos-manager), and put back when the hands mode ends or q1handsd stops. */
#define LITTLE_CPUFREQ "/sys/devices/system/cpu/cpu0/cpufreq/"
#define LITTLE_FLOOR_KHZ 1900800L

static long read_khz(const char *path)
{
	char b[32];
	FILE *f = fopen(path, "r");
	if (!f)
		return -1;
	long v = fgets(b, sizeof(b), f) ? strtol(b, NULL, 10) : -1;
	fclose(f);
	return v;
}

static void write_khz(const char *path, long v)
{
	FILE *f = fopen(path, "w");
	if (f) {
		fprintf(f, "%ld\n", v);
		fclose(f);
	}
}

static void little_floor(int on)
{
	static long saved = -1, set = 0;
	if (on) {
		long cap = read_khz(LITTLE_CPUFREQ "scaling_max_freq");
		long want = cap > 0 && cap < LITTLE_FLOOR_KHZ ? cap : LITTLE_FLOOR_KHZ;
		if (saved < 0) {
			saved = read_khz(LITTLE_CPUFREQ "scaling_min_freq");
			// already at our floor: left by a q1handsd that crashed or was killed while it held it (2026-12-12
			// review: that floor was then taken for the original and put back for good): the cluster's own minimum
			if (saved >= want)
				saved = read_khz(LITTLE_CPUFREQ "cpuinfo_min_freq");
		}
		if (saved < 0 || want == set)
			return;
		write_khz(LITTLE_CPUFREQ "scaling_min_freq", want);
		fprintf(stderr, "q1handsd: hands tracked: the little cores' floor %ld MHz\n", want / 1000);
		set = want;
	} else if (set) {
		write_khz(LITTLE_CPUFREQ "scaling_min_freq", saved);
		fprintf(stderr, "q1handsd: the little cores' floor back to %ld MHz\n", saved / 1000);
		set = 0;
		saved = -1;
	}
}

static int v72_engine(void)
{
	static int64_t checked;
	static int on;
	int64_t t = now_ns();
	if (checked && t - checked < 5000000000LL)
		return on;
	checked = t;
	on = 0;
	DIR *d = opendir("/proc");
	struct dirent *e;
	while (d && (e = readdir(d)) && !on) {
		if (e->d_name[0] < '1' || e->d_name[0] > '9')
			continue;
		char path[300], comm[32] = {0};
		snprintf(path, sizeof(path), "/proc/%s/comm", e->d_name);
		FILE *f = fopen(path, "r");
		if (!f)
			continue;
		int ok = fgets(comm, sizeof(comm), f) && !strcmp(comm, "trackingservice\n");
		fclose(f);
		if (!ok)
			continue;
		snprintf(path, sizeof(path), "/proc/%s/maps", e->d_name);
		if (!(f = fopen(path, "r")))
			continue;
		char line[512];
		while (!on && fgets(line, sizeof(line), f))
			on = strstr(line, "libtrackingengines_v72.so") != NULL;
		fclose(f);
		break;
	}
	if (d)
		closedir(d);
	static int logged = -1;
	if (on != logged) {
		fprintf(stderr, "q1handsd: trackingservice's hand engine: %s\n", on ? "v72" : "the Quest 1's");
		logged = on;
	}
	return on;
}

/* libossdk's Optional flag after the state is not reliable (reads 1 with hands off, then the data is stack
 * garbage): the state is read only while getHandTrackingEnabled() says the system tracks hands.
 *
 * The state is read raw, with a time of 0, as Meta's own runtime does (libvrruntimeservice.so,
 * OSHandDataQuerier::ProcessNewHandTrackingPoseData passes 0; read in its code, 2026-12-04). With a time > 0
 * libossdk runs each hand through libposeprediction.so's HandPosePrediction to that time, and that predictor keeps only
 * 19 of the 22 joint angles (it zeroes 19-21) and rebuilds the bones from them: the little finger came out exactly
 * at rest whatever the hand did (worn, 2026-12-02: "the pinky never bends"). The raw sample is the camera frame's,
 * with its own time (sample_ns): driver_quest1 hands SteamVR its age and velocities, which predicts it to the
 * display time. The predictor also cost CPU at each call (sin/cos/atan2 per joint, two hands, 90 times a second). */
static void get_hands(struct q1hands_shm *m)
{
	void **vt = *(void ***)hands;
	m->hands_enabled = (uint32_t)(((u64_fn)vt[3])(hands) & 1);
	if (!m->hands_enabled) {
		memset(m->hand, 0, sizeof(m->hand));
		memset(m->raw, 0, sizeof(m->raw));
		return;
	}
	uint64_t sc = ((u64_fn)vt[2])(hands); /* Optional<float>: the float in the low 32 bits, has_value in byte 4 */
	float scale = 0;
	if ((sc >> 32) & 1) {
		uint32_t bits = (uint32_t)sc;
		memcpy(&scale, &bits, 4);
	}
	static float logged_scale;
	static int64_t logged_at;
	if (scale > 0 && fabsf(scale - logged_scale) > 0.005f * scale) { /* the engine's estimate, as it settles */
		fprintf(stderr, "q1handsd: hand scale %.4f from the engine\n", scale);
		logged_scale = scale;
		logged_at = now_ns();
	}
	if (scale > 0 && v72_engine()) {
		scale = read_kept_scale() > 0 ? kept_scale * V72_FROM_Q1 : scale * V72_SCALE;
	} else if (scale > 0 && scale != 1.0f && now_ns() - logged_at > 10000000000LL &&
		   fabsf(scale - read_kept_scale()) > 0.005f * scale) {
		/* the Quest 1 engine's, held 10 s (1.0 exactly is its start value, before it saw a hand) */
		keep_scale(scale);
	}
	m->hand_scale = scale;
	static struct hands_state s;
	const int64_t raw_time = 0; /* the raw state: see above */
	memset(&s, 0, sizeof(s));
	s = ((hands_get_state_fn)vt[0])(hands, &raw_time);
	memcpy(m->raw, s.b, sizeof(m->raw));
	parse_hand(s.b, &m->hand[0]);
	parse_hand(s.b + HAND_STRIDE, &m->hand[1]);
}

/* ---- controllers: only whether they are in use ---- */
#define MAXDEV 4
static struct { uint64_t id; uint32_t hand; } devs[MAXDEV];
static int ndevs;

static void refresh_devices(void)
{
	static uint64_t token;
	if (!hub)
		return;
	void **vt = *(void ***)hub;
	if (!((hub_changed_fn)vt[0])(hub, &token) && ndevs)
		return;
	struct dev_array a = ((hub_enum_fn)vt[1])(hub);
	ndevs = 0;
	for (uint64_t i = 0; a.data && i < a.count && ndevs < MAXDEV; i++) {
		const uint8_t *e = (const uint8_t *)a.data + i * 0xB8;
		memcpy(&devs[ndevs].id, e, 8);
		memcpy(&devs[ndevs].hand, e + 0x10, 4);
		ndevs++;
	}
}

/* Controller bits (OSSDK::Input::v1::Button, docs/tracking-ipc.md 4): 0 trigger, 1 home, 2 back, 3 stick click, 4-5
 * A/B (X/Y), 6-10 capacitive touches (trigger, stick, A/X, B/Y, thumb rest), 11-15 the same sensors' *proximity* (a
 * finger near: the hand holding the controller or the table it lies on sets them, Monado does not use them), 16-17
 * the trigger and grip as buttons. 2026-12-02: counting every bit, a controller lying still read "in use" all the time
 * and the hands mode turned back to the controllers 12 ms after each switch, once a second. */
#define CTL_EVENT_BITS 0x307FFu  /* presses and touches, no proximity */
#define CTL_PRESS_BITS 0x3003Fu  /* presses only */

/* [0] left (handedness 1), [1] right (2): whether it is in use (presses, touches, trigger, grip, libossdk's "in hand":
 * the log's "ctl in use"); controller_events counts the starts of a use (a press or touch that begins, the trigger or
 * grip pulled, "in hand" turning on, a sleeping controller woken by a press) for driver_quest1's way back from hands
 * mode: a start, never a level (a sleeping controller keeps its last bits); and how fast it turns (its IMU reports
 * in hands mode once it is moved) */
static void get_controllers(struct q1hands_shm *m, int64_t t, int use[2])
{
	static struct { int valid; uint32_t mask; int trig, grip, in_hand; } prev[2];
	static uint32_t logged_mask[2];
	use[0] = use[1] = 0;
	m->controller_in_hand[0] = m->controller_in_hand[1] = 0;
	m->controller_connected[0] = m->controller_connected[1] = 0;
	m->controller_angvel[0] = m->controller_angvel[1] = -1.0f;
	refresh_devices();
	for (int i = 0; i < ndevs; i++) {
		int slot = devs[i].hand == 1 ? 0 : devs[i].hand == 2 ? 1 : -1;
		if (slot < 0)
			continue;
		m->controller_connected[slot] = 1;
		if (ctrls) {
			void **vt = *(void ***)ctrls;
			uint64_t r = ((is_in_hand_fn)vt[2])(ctrls, devs[i].id);
			/* Optional<bool>: value in byte 0, has_value in byte 1 [I] */
			m->controller_in_hand[slot] = ((r >> 8) & 1) && (r & 1);
			struct big_state s = ((ctrl_get_state_fn)vt[0])(ctrls, devs[i].id, t);
			if (s.b[0x98] && s.b[0x00]) { /* as q1trackd's get_ctrl_pose */
				float w[3];
				memcpy(w, s.b + 0x2c, 12);
				m->controller_angvel[slot] = __builtin_sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
			}
		}
		int valid = 0, trig_on = 0, grip_on = 0;
		uint32_t mask = 0;
		float trig = 0, grip = 0;
		if (cinput) {
			void **vt = *(void ***)cinput;
			struct big_state s = ((cin_get_buttons_fn)vt[1])(cinput, devs[i].id);
			if (s.b[0x98]) {
				valid = 1;
				for (int k = 0; k < 18; k++)
					if (s.b[k * 8] & 1)
						mask |= 1u << k;
				memcpy(&trig, s.b + 0x90, 4);
				memcpy(&grip, s.b + 0x94, 4);
				trig_on = trig > 0.25f;
				grip_on = grip > 0.25f;
			}
		}
		const int in_hand = m->controller_in_hand[slot];
		int start = 0;
		if (valid && prev[slot].valid)
			start = (mask & ~prev[slot].mask & CTL_EVENT_BITS) || (trig_on && !prev[slot].trig) ||
				(grip_on && !prev[slot].grip);
		else if (valid)
			start = (mask & CTL_PRESS_BITS) != 0;
		start |= in_hand && !prev[slot].in_hand;
		if (start)
			m->controller_events[slot]++;
		prev[slot].valid = valid, prev[slot].mask = mask, prev[slot].trig = trig_on, prev[slot].grip = grip_on;
		prev[slot].in_hand = in_hand;
		use[slot] = (mask & CTL_EVENT_BITS) || trig > 0.1f || grip > 0.1f || in_hand;
		/* in hands mode, every change of the bits (proximity included), for the next worn test */
		if (m->hands_enabled && mask != logged_mask[slot]) {
			fprintf(stderr, "q1handsd: hands mode: %s controller bits %05x (valid %d, trigger %.2f, grip %.2f, in hand %d)%s\n",
				slot ? "right" : "left", mask, valid, trig, grip, in_hand, start ? ": a use starts" : "");
			logged_mask[slot] = mask;
		}
	}
}

/* ---- the hand tracking preference ---- */
static int pref_hands = -1; /* what we last set, -1 = never */
static int we_set;

static void set_hands_pref(int on)
{
	char cmd[160];
	snprintf(cmd, sizeof(cmd), "/system/bin/oculuspreferences --setc hand_tracking_enabled %s >/dev/null 2>&1 &",
		 on ? "true" : "false");
	system(cmd);
	pref_hands = on;
	we_set = 1;
	fprintf(stderr, "q1handsd: hand_tracking_enabled -> %s\n", on ? "true" : "false");
}

/* The hands asked for and not taken up (q1hands_asked.h). The count is on the tmpfs: a repair restarts this program too. */
#define REPAIRS_PATH "/run/q1track/hands-repairs"
static int repairs_done(void)
{
	int n = 0;
	FILE *f = fopen(REPAIRS_PATH, "r");
	if (f) {
		const int c = fgetc(f); /* one digit (no fscanf: glibc's header names one that bionic lacks) */
		n = c >= '0' && c <= '9' ? c - '0' : 0;
		fclose(f);
	}
	return n;
}

static void ask_again(struct q1hands_asked *a, enum q1hands_asked_do what)
{
	if (what == Q1HANDS_REPAIR) {
		FILE *f = fopen(REPAIRS_PATH, "w");
		if (f) {
			fprintf(f, "%d\n", a->repairs);
			fclose(f);
		}
		fprintf(stderr, "q1handsd: the hands were asked for %d times and did not come: the tracking is started again\n",
			Q1HANDS_ASKS + 1);
		/* the whole stack: trackingservice alone leaves the cameras' readers without pictures */
		system("/usr/bin/systemd-run -q --collect --unit=q1-hands-repair /usr/local/sbin/holo-android-tracking restart "
		       ">/dev/null 2>&1 &");
		return;
	}
	if (a->asks == 1)
		fprintf(stderr, "q1handsd: the hands do not come: asked for again\n");
	/* off, then on: the same value again would be no change */
	system("(/system/bin/oculuspreferences --setc hand_tracking_enabled false; "
	       "/system/bin/oculuspreferences --setc hand_tracking_enabled true) >/dev/null 2>&1 &");
}

static int read_policy(void) /* 0 off, 1 auto, 2 hands */
{
	/* /tmp/quest1-hands: the SteamVR setting (driver_quest1), "auto" or "off"; /etc/quest1-hands: a fixed override
	 * ("hands" = hands only), used when the setting says off or the file is absent */
	char w[16] = {0};
	FILE *f = fopen("/tmp/quest1-hands", "r");
	if (f) {
		if (!fgets(w, sizeof(w), f))
			w[0] = 0;
		fclose(f);
		if (!strncmp(w, "auto", 4))
			return 1;
	}
	w[0] = 0;
	f = fopen("/etc/quest1-hands", "r");
	if (f) {
		if (!fgets(w, sizeof(w), f))
			w[0] = 0;
		fclose(f);
	}
	return !strncmp(w, "auto", 4) ? 1 : !strncmp(w, "hands", 5) ? 2 : 0;
}

/* skeleton file written by "skeleton": the bind pose of both hands, from Meta's runtime library */
struct skel_file {
	uint32_t magic;
	float rot[2][Q1HANDS_SKEL_BONES][4];
	float pos[2][Q1HANDS_SKEL_BONES][3];
	int16_t parent[Q1HANDS_SKEL_BONES];
};
#define SKEL_MAGIC 0x4c454b53u
#define SKEL_PATH "/run/q1track/handskel.bin"

/* Meta's hand mesh (ovrHandMesh). vrapi_GetHandMesh (read in the system's libvrapiimpl.so, 2026-12-01) loads it through
 * Java's AssetManager, which this process has not got, from the app's resource res/raw/hand_left.ovrhandmesh_v0
 * (0x31d20 bytes, header version 0xdf000001), and makes the right hand from it by negating the positions and
 * normals and swapping each triangle's first and third index. q1-vrapi-extract unpacks that resource next to the
 * libraries; this does the rest. Layout: version, NumVertices, NumIndices, then from 0x40 positions[3000] (xyz),
 * indices[18000] (int16), normals[3000], uv0[3000] (xy), blend indices[3000] (4 x int16), blend weights[3000]
 * (4 floats). */
#define MESH_BYTES 0x31d20
#define MESH_POS 0x40
#define MESH_IDX 0x8ce0
#define MESH_NRM 0x11980
#define MESH_BONE 0x203e0
#define MESH_WEIGHT 0x261a0

static int do_mesh(const char *src, const char *out)
{
	static uint32_t buf[MESH_BYTES / 4];
	const uint8_t *b = (const uint8_t *)buf;
	int fd = open(src, O_RDONLY);
	if (fd < 0 || read(fd, buf, sizeof(buf)) != (long)sizeof(buf) || buf[0] != 0xdf000001u) {
		fprintf(stderr, "q1handsd: no hand mesh in %s\n", src);
		if (fd >= 0)
			close(fd);
		return 1;
	}
	close(fd);
	uint32_t nv = buf[1], ni = buf[2];
	if (nv == 0 || nv > Q1HANDS_MESH_MAX_V || ni == 0 || ni > Q1HANDS_MESH_MAX_I || ni % 3) {
		fprintf(stderr, "q1handsd: hand mesh %s: %u vertices, %u indices\n", src, nv, ni);
		return 1;
	}
	static struct q1hands_mesh_file f;
	f.magic = Q1HANDS_MESH_MAGIC;
	f.version = 1;
	for (int h = 0; h < 2; h++) {
		struct q1hands_mesh_hand *o = &f.hand[h];
		o->nv = nv, o->ni = ni;
		memcpy(o->pos, b + MESH_POS, nv * 12);
		memcpy(o->nrm, b + MESH_NRM, nv * 12);
		memcpy(o->idx, b + MESH_IDX, ni * 2);
		memcpy(o->bone, b + MESH_BONE, nv * 8);
		memcpy(o->weight, b + MESH_WEIGHT, nv * 16);
		for (uint32_t i = 0; i < ni; i++)
			if (o->idx[i] < 0 || (uint32_t)o->idx[i] >= nv) {
				fprintf(stderr, "q1handsd: hand mesh: index %u out of range\n", i);
				return 1;
			}
		for (uint32_t v = 0; v < nv; v++)
			for (int k = 0; k < 4; k++)
				if (o->bone[v][k] < 0 || o->bone[v][k] >= Q1HANDS_SKEL_BONES)
					o->bone[v][k] = 0, o->weight[v][k] = 0;
		if (h == 1) { /* the right hand, as vrapi_GetHandMesh makes it */
			for (uint32_t v = 0; v < nv; v++)
				for (int k = 0; k < 3; k++)
					o->pos[v][k] = -o->pos[v][k], o->nrm[v][k] = -o->nrm[v][k];
			for (uint32_t i = 0; i + 2 < ni; i += 3) {
				int16_t t = o->idx[i];
				o->idx[i] = o->idx[i + 2], o->idx[i + 2] = t;
			}
		}
	}
	fd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0 || write(fd, &f, sizeof(f)) != (long)sizeof(f)) {
		fprintf(stderr, "q1handsd: cannot write %s\n", out);
		if (fd >= 0)
			close(fd);
		return 1;
	}
	close(fd);
	fprintf(stderr, "q1handsd: hand mesh written to %s (%u vertices, %u indices a hand)\n", out, nv, ni);
	return 0;
}

static int do_skeleton(const char *out, const char *lib, const char *mesh_out)
{
	void *l = dlopen(lib, RTLD_NOW);
	if (!l) {
		fprintf(stderr, "q1handsd: dlopen %s: %s\n", lib, dlerror());
		return 1;
	}
	int (*get)(void *, int, void *) = (int (*)(void *, int, void *))dlsym(l, "vrapi_GetHandSkeleton");
	if (!get) {
		fprintf(stderr, "q1handsd: no vrapi_GetHandSkeleton\n");
		return 1;
	}
	static struct skel_file f;
	f.magic = SKEL_MAGIC;
	for (int h = 0; h < 2; h++) {
		static uint32_t buf[0x1000];
		memset(buf, 0, sizeof(buf));
		buf[0] = 0xdf300001u; /* header version */
		if (get(NULL, h + 1, buf) != 0 || buf[1] != Q1HANDS_SKEL_BONES) {
			fprintf(stderr, "q1handsd: vrapi_GetHandSkeleton(%d) failed (%u bones)\n", h + 1, buf[1]);
			return 1;
		}
		/* header 8 words, then 24 ovrPosef (x y z w, then x y z), then 24 int16 parents */
		const float *p = (const float *)(buf + 8);
		for (int b = 0; b < Q1HANDS_SKEL_BONES; b++) {
			memcpy(f.rot[h][b], p + b * 7, 16);
			memcpy(f.pos[h][b], p + b * 7 + 4, 12);
		}
		memcpy(f.parent, p + Q1HANDS_SKEL_BONES * 7, sizeof(f.parent));
	}
	int fd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0 || write(fd, &f, sizeof(f)) != (long)sizeof(f)) {
		fprintf(stderr, "q1handsd: cannot write %s\n", out);
		return 1;
	}
	close(fd);
	fprintf(stderr, "q1handsd: skeleton written to %s\n", out);
	/* the mesh resource sits next to the library (q1-vrapi-extract) */
	char src[512];
	const char *slash = strrchr(lib, '/');
	snprintf(src, sizeof(src), "%.*s/hand_left.ovrhandmesh_v0", slash ? (int)(slash - lib) : 1, slash ? lib : ".");
	return do_mesh(src, mesh_out);
}

static void load_skeleton(struct q1hands_shm *m)
{
	static struct skel_file f;
	int fd = open(SKEL_PATH, O_RDONLY);
	if (fd < 0 || read(fd, &f, sizeof(f)) != (long)sizeof(f) || f.magic != SKEL_MAGIC) {
		fprintf(stderr, "q1handsd: no hand skeleton (%s)\n", SKEL_PATH);
		if (fd >= 0)
			close(fd);
		return;
	}
	close(fd);
	memcpy(m->bind_rot, f.rot, sizeof(f.rot));
	memcpy(m->bind_pos, f.pos, sizeof(f.pos));
	memcpy(m->bind_parent, f.parent, sizeof(f.parent));
	m->skeleton_valid = 1;
}

static int do_dump(double seconds)
{
	static struct q1hands_shm m;
	int64_t t0 = now_ns();
	while (!stop && now_ns() - t0 < (int64_t)(seconds * 1e9)) {
		int64_t t = now_ns();
		get_hands(&m);
		printf("%.2f enabled %u scale %.3f\n", (t - t0) / 1e9, m.hands_enabled, m.hand_scale);
		for (int h = 0; h < 2; h++) {
			struct q1hands_hand *o = &m.hand[h];
			printf("  %c status %u tracked %u ts %.3f root rot [%.3f %.3f %.3f %.3f] pos [%.3f %.3f %.3f] conf "
			       "[%.2f %.2f %.2f %.2f %.2f]\n",
			       h ? 'R' : 'L', o->status, o->tracked, o->sample_ns / 1e9, o->root_rot[0], o->root_rot[1],
			       o->root_rot[2], o->root_rot[3], o->root_pos[0], o->root_pos[1], o->root_pos[2],
			       o->confidence[0], o->confidence[1], o->confidence[2], o->confidence[3], o->confidence[4]);
		}
		fflush(stdout);
		sleep_until(t + 200000000LL);
	}
	return 0;
}

#define OFF 16 /* the header words (magic, version, seq, pid) stay as the writer made them */

static int do_serve(double hz)
{
	mkdir("/run/q1track", 0755);
	int fd = open(Q1HANDS_SHM_PATH ".tmp", O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0 || ftruncate(fd, sizeof(struct q1hands_shm)) < 0) {
		fprintf(stderr, "q1handsd: cannot create %s\n", Q1HANDS_SHM_PATH);
		return 1;
	}
	struct q1hands_shm *m = mmap(NULL, sizeof(*m), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (m == MAP_FAILED) {
		fprintf(stderr, "q1handsd: mmap failed\n");
		return 1;
	}
	m->magic = Q1HANDS_MAGIC;
	m->version = Q1HANDS_VERSION;
	m->writer_pid = (uint32_t)getpid();
	load_skeleton(m);
	/* the file driver_quest1 (user steamos) writes for q1handviz: made here, as the directory is root's */
	/* and that carries the driver's mode request. Never made smaller: the driver and q1handviz map it */
	const volatile struct q1handviz_shm *viz = NULL;
	int vfd = open(Q1HANDVIZ_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0666);
	if (vfd >= 0) {
		struct stat vst;
		fchmod(vfd, 0666);
		if (fstat(vfd, &vst) == 0 && vst.st_size < Q1HANDVIZ_FILE_SIZE && ftruncate(vfd, Q1HANDVIZ_FILE_SIZE) != 0)
			fprintf(stderr, "q1handsd: handviz file size failed\n");
		void *vp = mmap(NULL, sizeof(struct q1handviz_shm), PROT_READ, MAP_SHARED, vfd, 0);
		if (vp != MAP_FAILED)
			viz = vp;
		close(vfd);
	}
	/* each hand result announced by the engine library, each new sample to driver_quest1 (q1hands_wake.h) */
	struct q1hands_wake *wake = q1hands_wake_make(Q1HANDS_WAKE_PATH);
	if (!wake)
		fprintf(stderr, "q1handsd: no %s: samples looked for at %.0f Hz\n", Q1HANDS_WAKE_PATH, hz);
	uint32_t results = wake ? __atomic_load_n(&wake->results, __ATOMIC_ACQUIRE) : 0;
	int woken = 0, woken_n = 0, late_n = 0, updates_n = 0;
	int64_t announced = 0; /* the last result that brought a new sample */
	int64_t raw_seen[2] = {0, 0};
	rename(Q1HANDS_SHM_PATH ".tmp", Q1HANDS_SHM_PATH);
	fprintf(stderr, "q1handsd: publishing at %.0f Hz in %s\n", hz, Q1HANDS_SHM_PATH);

	int64_t next = now_ns(), last_policy = 0, last_switch = 0, last_log = 0;
	int policy = 0, use_ctl = 0;
	struct q1hands_asked asked = {0, 0, repairs_done()};
	int64_t left_on = 0;
	uint32_t last_status[2] = {~0u, ~0u}, last_tracked[2] = {2, 2};
	int64_t last_sample[2] = {0, 0};
	int new_samples[2] = {0, 0};
	static struct q1hands_shm w; /* built here, copied under the seqlock */
	memcpy(&w, m, sizeof(w));
	while (!stop) {
		int64_t t = now_ns();
		const int policy_read = t - last_policy > 1000000000LL;
		if (policy_read) {
			int p = read_policy();
			if (p != policy)
				fprintf(stderr, "q1handsd: policy %d\n", p);
			policy = p;
			last_policy = t;
		}
		get_head(t, &w);
		get_hands(&w);
		/* announced from trackingservice's callback, once it returned: the state should be there [I]; if it is not, a
		 * moment later (at most 3 ms, then the next update as before) */
		for (int k = 0; woken && k < 3 && w.hand[0].sample_ns == raw_seen[0] && w.hand[1].sample_ns == raw_seen[1]; k++) {
			late_n += k == 0;
			sleep_until(now_ns() + 1000000);
			t = now_ns();
			get_head(t, &w);
			get_hands(&w);
		}
		const int fresh = w.hand[0].sample_ns != raw_seen[0] || w.hand[1].sample_ns != raw_seen[1];
		raw_seen[0] = w.hand[0].sample_ns, raw_seen[1] = w.hand[1].sample_ns;
		if (woken && fresh)
			announced = t;
		woken_n += woken, updates_n++;
		if (policy_read) /* once a second: the cap may have changed */
			little_floor(w.hands_enabled != 0);
		w.mode = w.hands_enabled ? Q1HANDS_MODE_HANDS : Q1HANDS_MODE_CONTROLLERS;
		int use[2];
		get_controllers(&w, t, use);
		use_ctl = use[0] || use[1];
		/* in hands mode, what driver_quest1 switches back on (controller_events, controller_angvel) */
		static int64_t moved_log[2];
		for (int h = 0; h < 2 && w.hands_enabled; h++) {
			if (w.controller_angvel[h] > 0.5f && t - moved_log[h] > 2000000000LL) {
				moved_log[h] = t;
				fprintf(stderr, "q1handsd: hands mode: %s controller turning %.2f rad/s\n", h ? "right" : "left",
					w.controller_angvel[h]);
			}
		}

		/* mode policy: never touched while /etc/quest1-hands is "off" (what we set is put back) */
		if (policy == 0) {
			if (we_set && pref_hands == 1)
				set_hands_pref(0);
			we_set = 0;
		} else if (t - last_switch > 500000000LL) {
			/* "auto": driver_quest1 decides (controllers.cpp, State::UpdateMode: hands once both controllers lie
			 * still and untouched, controllers the moment one is touched or picked up) and writes its request in the
			 * handviz file at its update rate; read here at ours, so the switch starts within ~10 ms. Without a
			 * fresh request (SteamVR not running) the controllers. 2026-12-01: this used to decide by itself from
			 * libossdk's buttons and "in hand" (3 s idle, presses only), which switched with controllers in hand. */
			int cur = pref_hands < 0 ? (int)w.hands_enabled : pref_hands;
			int want = 0;
			if (policy == 2)
				want = 1;
			else if (viz && viz->magic == Q1HANDVIZ_MAGIC && t - viz->wantNs < 1000000000LL)
				want = viz->wantHands != 0;
			if (want != cur) {
				set_hands_pref(want);
				last_switch = t;
			}
		}
		const enum q1hands_asked_do todo = q1hands_asked_step(&asked, t, policy && pref_hands == 1, w.hands_enabled != 0,
								      w.head_valid != 0);
		if (todo != Q1HANDS_FINE)
			ask_again(&asked, todo);
		if (q1hands_left_on(&left_on, t, policy && pref_hands == 0, w.hands_enabled != 0))
			set_hands_pref(0);

		for (int h = 0; h < 2; h++)
			if (w.hand[h].status != last_status[h] || w.hand[h].tracked != last_tracked[h]) {
				fprintf(stderr, "q1handsd: hand %c status %u tracked %u conf %.2f %.2f %.2f %.2f %.2f\n",
					h ? 'R' : 'L', w.hand[h].status, w.hand[h].tracked, w.hand[h].confidence[0],
					w.hand[h].confidence[1], w.hand[h].confidence[2], w.hand[h].confidence[3],
					w.hand[h].confidence[4]);
				last_status[h] = w.hand[h].status;
				last_tracked[h] = w.hand[h].tracked;
			}
		/* 2026-12-01: the worn test of 2026-11-17 showed no hand and nothing said where the chain broke: while the system
		 * tracks hands, every 2 s (30 s otherwise) the verdict inputs, each hand's sample age (ms against our own
		 * CLOCK_MONOTONIC: it must be small, driver_quest1 drops a sample older than 250 ms) and the head's validity */
		/* the hands' sample rate: new samples (a new sample_ns) of tracked hands */
		for (int h = 0; h < 2; h++)
			if (w.hand[h].tracked && w.hand[h].sample_ns != last_sample[h]) {
				last_sample[h] = w.hand[h].sample_ns;
				new_samples[h]++;
			}
		if (t - last_log > (w.hands_enabled ? 2000000000LL : 30000000000LL)) {
			const double secs = last_log ? (t - last_log) / 1e9 : 1;
			fprintf(stderr,
				"q1handsd: mode %u enabled %u head_valid %u ctl in use %d connected %u %u in hand %u %u"
				" | L tracked %u status %u age %.0f ms %.1f/s | R tracked %u status %u age %.0f ms %.1f/s\n",
				w.mode, w.hands_enabled, w.head_valid, use_ctl, w.controller_connected[0],
				w.controller_connected[1], w.controller_in_hand[0], w.controller_in_hand[1], w.hand[0].tracked,
				w.hand[0].status, (t - w.hand[0].sample_ns) / 1e6, new_samples[0] / secs, w.hand[1].tracked,
				w.hand[1].status, (t - w.hand[1].sample_ns) / 1e6, new_samples[1] / secs);
			if (w.hands_enabled)
				fprintf(stderr, "q1handsd: %.1f updates/s, %.1f of them for a result announced, %.1f not there yet\n",
					updates_n / secs, woken_n / secs, late_n / secs);
			woken_n = late_n = updates_n = 0;
			new_samples[0] = new_samples[1] = 0;
			if (w.hands_enabled)
				for (int h = 0; h < 2; h++) {
					/* each finger's bend: its three joints' mean turn away from the bind pose, degrees (the little
					 * finger read 0 in every sample when libossdk predicted the state: get_hands) */
					float bend[5] = {0};
					static const int first[5] = {3, 6, 9, 12, 16};
					for (int f = 0; f < 5 && w.skeleton_valid && w.hand[h].tracked; f++)
						for (int j = first[f]; j < first[f] + 3; j++) {
							const float *q = w.hand[h].bone_rot[j], *b = w.bind_rot[h][j];
							float d = q[0] * b[0] + q[1] * b[1] + q[2] * b[2] + q[3] * b[3];
							d = d < 0 ? -d : d;
							bend[f] += 2 * acosf(d > 1 ? 1 : d) * 57.29578f / 3;
						}
					fprintf(stderr, "q1handsd: %c bends (deg, thumb index middle ring pinky) %.0f %.0f %.0f %.0f %.0f\n",
						h ? 'R' : 'L', bend[0], bend[1], bend[2], bend[3], bend[4]);
				}
			if (w.hands_enabled)
				for (int h = 0; h < 2; h++) {
					const uint8_t *r = w.raw + h * HAND_STRIDE;
					fprintf(stderr, "q1handsd: raw %c root rot %.3f %.3f %.3f %.3f pos %.3f %.3f %.3f conf %.2f %.2f"
							" %.2f %.2f %.2f first words %08x %08x %08x %08x\n",
						h ? 'R' : 'L', w.hand[h].root_rot[0], w.hand[h].root_rot[1], w.hand[h].root_rot[2],
						w.hand[h].root_rot[3], w.hand[h].root_pos[0], w.hand[h].root_pos[1],
						w.hand[h].root_pos[2], w.hand[h].confidence[0], w.hand[h].confidence[1],
						w.hand[h].confidence[2], w.hand[h].confidence[3], w.hand[h].confidence[4],
						*(const uint32_t *)r, *(const uint32_t *)(r + 4), *(const uint32_t *)(r + 8),
						*(const uint32_t *)(r + 12));
				}
			last_log = t;
		}

		w.update_ns = t;
		w.updates++;
		m->seq++;
		__atomic_thread_fence(__ATOMIC_RELEASE);
		memcpy((char *)m + OFF, (char *)&w + OFF, sizeof(w) - OFF);
		__atomic_thread_fence(__ATOMIC_RELEASE);
		m->seq++;
		if (wake && fresh && (w.hand[0].tracked || w.hand[1].tracked))
			q1hands_wake_signal(&wake->samples);
		/* the rate: hz while the system tracks hands; 30 Hz while the controllers are tracked and the hands mode may be
		 * asked for (the request is seen within 33 ms; the cameras take 1-2 s); 2 Hz while the setting is off (the SteamVR
		 * driver still looks at who is connected, and allows for the gaps: listedAt). 2026-12-04: 90 Hz all the time was ~0.8 % of a core with the setting off. */
		const double rate = w.hands_enabled ? hz : policy ? 30 : 2;
		/* 2026-12-23: with the results announced, an update for each (~30 a second) and one every 40 ms at least */
		if (wake && w.hands_enabled) {
			const int64_t now = now_ns();
			next = t + q1hands_wake_period(now, announced, (int64_t)(1e9 / rate));
			woken = q1hands_wake_wait(&wake->results, results, next);
			results = __atomic_load_n(&wake->results, __ATOMIC_ACQUIRE);
			continue;
		}
		woken = 0;
		next += (int64_t)(1e9 / rate);
		if (next < t)
			next = t;
		sleep_until(next);
	}
	if (we_set && pref_hands == 1)
		set_hands_pref(0);
	little_floor(0);
	unlink(Q1HANDS_SHM_PATH);
	return 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	if (argc >= 3 && !strcmp(argv[1], "skeleton"))
		return do_skeleton(argv[2], argc > 3 ? argv[3] : "/data/local/tmp/q1vrapi/libvrapiimpl.so",
				   argc > 4 ? argv[4] : Q1HANDS_MESH_PATH);
	if (argc < 2 || (strcmp(argv[1], "serve") && strcmp(argv[1], "dump"))) {
		fprintf(stderr, "usage: %s serve [hz] | dump [seconds] | skeleton <out> [lib] [mesh]\n", argv[0]);
		return 2;
	}
	if (load_ossdk() < 0)
		return 1;
	if (!strcmp(argv[1], "dump"))
		return do_dump(argc > 2 ? atof(argv[2]) : 1);
	return do_serve(argc > 2 ? atof(argv[2]) : 90);
}
