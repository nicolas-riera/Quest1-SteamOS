// quest1_vrlink: part of libquest1_v4l2.so, for Steam Link VR's headset client (vrlink: a PC's SteamVR on the headset).
//
// vrlink tells the PC what the headset and its controllers are with the properties SteamVR gives it here (tracking
// system, model, serial, render model, input profile, controller type...), and the PC's driver_vrlink sets up its
// devices from them. Two things went wrong with what SteamVR gives it on this headset (2026-11-11):
//  - vrlink only ships default bindings for Knuckles and Steam Frame controllers, so SteamVR gives the Touch
//    controllers the Knuckles ones and shows vrlink a simulated Valve Index ("Index", LHR-FFFFFFF0, Knuckles
//    controllers). The PC then does not know the headset model and never activates it.
//  - our own identity (tracking system "quest1", {quest1} input profile) means nothing to the PC either.
// So vrlink, and no other process, reads the identity Steam Link's Android app gives a Quest 1 once patched to run
// on it (github.com/MisterAnderson91/quest1-steamlink-patcher, MIT: its hmd_config.json "vr_monterey" entry and
// controller_config.json Quest 1 Touch names): an "Oculus Quest" with Quest 1 Touch controllers, which the PC
// drives with SteamVR's own Oculus profiles and render models. Nothing of Valve's is changed: the properties are
// answered in vrlink's process, through its IVRSystem.
//
// The headset's model starts with "Deckard" (the Steam Frame's code name): the PC's driver_vrlink takes a model
// starting with "steam frame" or "deckard" (any case) for a Steam Frame, and only then is the PC's SteamVR in the
// Frame's dashboard mode (SteamVRClientUnified: no dashboard of its own, its panels go to the headset's dashboard;
// "ThirdPartyClient" otherwise) and uses the Frame's stream profile (2026-11-11). The model is the only thing it
// looks at for that, and it is also the name the PC shows.
#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <link.h> // dl_iterate_phdr
#include <errno.h> // program_invocation_short_name
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "quest1_v4l2.h"
#include "quest1_gate_pool.h"
#include "quest1_head_line.h"
#include "quest1_hmd_read.h"
#include "quest1_pose_lead.h"
#include "quest1_recv_batch.h"
#include "quest1_dead_link.h"
#include "quest1_vrlink_caps.h"
#include "quest1_vrlink_role.h"
#include "quest1_vrlink_tick.h"
#include "quest1_own_pace.h"
#include "../monado/src/xrt/compositor/main/quest1_direct_proto.h"
#include "../steamvr-quest1/handviz_shm.h"
#include "../steamvr-quest1/quest1_hmd_pose.h"
#include "../vklayer-steamvr/quest1_views.h"
#include "../vklayer-steamvr/quest1_logcap.h" // quest1-log off: no stall records
#include "quest1_decode_said.h"
#include "quest1_late_start.h"

#define EXPORT __attribute__((visibility("default")))

// IVRSystem_026's methods, counted in its vtable (openvr.h; float at 23 confirmed in vrlink's own calls)
enum { SLOT_FLOAT = 23, SLOT_STRING = 28, NSLOTS = 512 };

typedef uint32_t (*get_string_t)(void *self, uint32_t dev, int prop, char *buf, uint32_t size, int *err);
typedef float (*get_float_t)(void *self, uint32_t dev, int prop, int *err);

static const struct
{
	int prop;
	const char *v[3]; // HMD, left, right
} idents[] = {
    {1000 /* TrackingSystemName */, {"oculus", "oculus", "oculus"}},
    {1001 /* ModelNumber */, {"Deckard (Oculus Quest)", "Oculus Quest (Left Controller)", "Oculus Quest (Right Controller)"}},
    {1002 /* SerialNumber */, {"VRLINKHMDQUEST1", "VRLINKQ1_Controller_Left", "VRLINKQ1_Controller_Right"}},
    {1003 /* RenderModelName */, {"generic_hmd", "oculus_quest_controller_left", "oculus_quest_controller_right"}},
    {1005 /* ManufacturerName */, {"Oculus", "Oculus", "Oculus"}},
    {1035 /* ResourceRoot */, {"vrlink", "vrlink", "vrlink"}},
    {1036 /* RegisteredDeviceType */,
     {"oculus/VRLINKHMDQUEST1", "oculus/VRLINKQ1_Controller_Left", "oculus/VRLINKQ1_Controller_Right"}},
    {1037 /* InputProfilePath */,
     {"{oculus}/input/rift_profile.json", "{oculus}/input/touch_profile.json", "{oculus}/input/touch_profile.json"}},
    {7000 /* ControllerType */, {"rift", "oculus_touch", "oculus_touch"}},
};

static get_string_t real_string;
static get_float_t real_float;
static void *real_system; // vrlink's IVRSystem, for raw_pose's controllers (wmr_as_touch)
// a copy of vrclient's vtable with two methods replaced, and the two words before it (offset to top and type
// info, which RTTI reads); the class behind IVRSystem has more methods than the interface, so the copy goes on
// to the end of the mapping or NSLOTS
static void *vtable_copy[2 + NSLOTS];
static void **const vtable = vtable_copy + 2;
static signed char roles[64]; // role + 1 of each device index, 0 when not known yet

static int role_of(void *self, uint32_t dev)
{
	if (dev == 0)
		return HMD;
	if (dev >= sizeof(roles) || !roles[dev]) {
		// the hands from the model SteamVR shows (ours, or the simulated "Knuckles Left")
		char model[128] = "";
		int err = 0;
		real_string(self, dev, 1001, model, sizeof(model), &err);
		const bool haveModel = !err;
		char serial[128] = "";
		err = 0;
		real_string(self, dev, 1002, serial, sizeof(serial), &err);
		int r = quest1_vrlink_role(haveModel ? model : NULL, err ? NULL : serial);
		if (dev >= sizeof(roles))
			return r;
		roles[dev] = (signed char)(r + 1);
	}
	return roles[dev] - 1;
}

// vrlink forwards a controller's buttons and axes to the PC only for the Frame's controllers: each frame it reads
// the hand's Prop_ControllerType_String into a 1024-byte buffer, and anything but "frame_controller" stops there
// ("Unsupported Prop_ControllerType_String", vrlink.bin 0x563b0). It then reads each control by its Frame path
// (input_path() below). The identity it sends to the PC reads the same property into 128 bytes, and must stay
// "oculus_touch" (the PC's SteamVR then gives games the Touch controllers). So only that 1024-byte read is told
// "frame_controller".
#define INPUT_TYPE_BUF 1024

static uint32_t string_prop(void *self, uint32_t dev, int prop, char *buf, uint32_t size, int *err)
{
	int role = role_of(self, dev);
	if (prop == 7000 && size == INPUT_TYPE_BUF && (role == LEFT || role == RIGHT)) {
		static const char ft[] = "frame_controller";
		if (err)
			*err = buf ? 0 : 3;
		if (buf)
			memcpy(buf, ft, sizeof(ft));
		return sizeof(ft);
	}
	for (unsigned i = 0; role != OTHER && i < sizeof(idents) / sizeof(idents[0]); i++) {
		if (idents[i].prop != prop)
			continue;
		const char *v = idents[i].v[role];
		if (prop == 1001 || prop == 1003) { // a Quest 2 or 3 controller in that hand now (they can be swapped)
			char model[128] = "";
			int e = 0;
			real_string(self, dev, 1001, model, sizeof(model), &e);
			const char *kind = quest1_vrlink_kind(prop, role, e ? NULL : model);
			if (kind)
				v = kind;
		}
		uint32_t n = (uint32_t)strlen(v) + 1;
		if (err)
			*err = buf && size < n ? 3 /* TrackedProp_BufferTooSmall */ : 0;
		if (buf && size >= n)
			memcpy(buf, v, n);
		return n;
	}
	return real_string(self, dev, prop, buf, size, err);
}

// Copies an object's vtable into copy (2 + NSLOTS words: offset to top and type info, which RTTI reads, then the
// methods; the class behind an interface has more methods than the interface, so the copy goes on to the end of the
// mapping or NSLOTS) and returns the copy's methods, or NULL when the vtable does not have more than min_slots.
static void **copy_vtable(void *obj, void **copy, size_t min_slots)
{
	void **vt = *(void ***)obj;
	uintptr_t start = 0, end = 0, a = (uintptr_t)vt;
	FILE *maps = fopen("/proc/self/maps", "r");
	char line[512];
	while (maps && fgets(line, sizeof(line), maps)) {
		unsigned long lo, hi;
		if (sscanf(line, "%lx-%lx", &lo, &hi) == 2 && a >= lo && a < hi) {
			start = lo;
			end = hi;
			break;
		}
	}
	if (maps)
		fclose(maps);
	size_t slots = end ? (end - a) / sizeof(void *) : 0;
	if (slots > NSLOTS)
		slots = NSLOTS;
	if (slots <= min_slots || a < start + 2 * sizeof(void *))
		return NULL;
	memcpy(copy, vt - 2, (2 + slots) * sizeof(void *));
	return copy + 2;
}

static void patch(void *sys)
{
	void ***obj = sys;
	if (*obj == vtable)
		return;
	void **vt = *obj;
	get_string_t s = (get_string_t)vt[SLOT_STRING];
	// the slot is the string getter: the HMD's model comes back (anything else and nothing is changed)
	char model[128] = "";
	int err = -1;
	uint32_t n = s(sys, 0, 1001, model, sizeof(model), &err);
	if (err != 0 || n < 2 || n > sizeof(model) || strlen(model) + 1 != n) {
		fprintf(stderr, "quest1_v4l2: vrlink: IVRSystem not as expected (%u, error %d): identity left alone\n", n, err);
		return;
	}
	if (!copy_vtable(sys, vtable_copy, SLOT_STRING)) {
		fprintf(stderr, "quest1_v4l2: vrlink: IVRSystem's vtable not found in the mappings: identity left alone\n");
		return;
	}
	real_string = s;
	real_float = (get_float_t)vt[SLOT_FLOAT];
	real_system = sys;
	vtable[SLOT_STRING] = (void *)string_prop;
	*obj = vtable;
	fprintf(stderr, "quest1_v4l2: vrlink: identity of a \"Deckard (Oculus Quest)\" with Quest 1 Touch controllers "
	        "(SteamVR shows %s)\n", model);
}

// vrlink reads a controller's controls by their paths (IVRPaths: StringToHandle once, then ReadPathBatch each frame;
// vrlink.bin 0x54a18 for the buttons, 0x55840 for the axes): the Frame controller's, right a, b, x, y, menu, left
// dpad_down, dpad_right, dpad_left, dpad_up, view, both thumbstick, grip, bumper, trigger, system, thumbrest. It sends
// them to the PC in slots, in that order, and the PC's driver_vrlink fills the controller it shows games from the
// same slots: for our "oculus_touch" identity, in the Touch's own order (Windows driver_vrlink.dll 0x180a16385;
// 0x180a16dcb for the Frame's). Each path vrlink asks for is replaced here by our Touch control that the PC reads
// from that slot (2026-11-16: before this, Frame names did not exist on our controllers and the trigger, in the
// Frame's trigger slot, moved the stick on the PC). Paths not listed (bumper, thumbstick click, menu...) fill slots
// the PC's Touch does not read, and are left as they are.
static const struct
{
	const char *frame, *touch;
} input_paths[] = {
    // buttons: a, b (right) and x, y (left); the left menu button; the stick's click
    {"/user/hand/right/input/a/click", "/user/hand/right/input/a/click"},
    {"/user/hand/right/input/b/click", "/user/hand/right/input/b/click"},
    {"/user/hand/right/input/y/click", "/user/hand/right/input/joystick/click"},
    {"/user/hand/left/input/dpad_down/click", "/user/hand/left/input/x/click"},
    {"/user/hand/left/input/dpad_right/click", "/user/hand/left/input/y/click"},
    {"/user/hand/left/input/dpad_left/click", "/user/hand/left/input/system/click"},
    {"/user/hand/left/input/dpad_up/click", "/user/hand/left/input/joystick/click"},
    // touches: the buttons', the trigger's, the stick's, the thumb rest's
    {"/user/hand/right/input/a/touch", "/user/hand/right/input/a/touch"},
    {"/user/hand/right/input/b/touch", "/user/hand/right/input/b/touch"},
    {"/user/hand/right/input/x/touch", "/user/hand/right/input/trigger/touch"},
    {"/user/hand/right/input/y/touch", "/user/hand/right/input/joystick/touch"},
    {"/user/hand/right/input/menu/touch", "/user/hand/right/input/thumbrest/touch"},
    {"/user/hand/left/input/dpad_down/touch", "/user/hand/left/input/x/touch"},
    {"/user/hand/left/input/dpad_right/touch", "/user/hand/left/input/y/touch"},
    {"/user/hand/left/input/dpad_left/touch", "/user/hand/left/input/trigger/touch"},
    {"/user/hand/left/input/dpad_up/touch", "/user/hand/left/input/joystick/touch"},
    {"/user/hand/left/input/view/touch", "/user/hand/left/input/thumbrest/touch"},
    // axes: the Frame's stick x, stick y and trigger slots are the Touch's trigger, stick x and stick y
    {"/user/hand/right/input/thumbstick/x", "/user/hand/right/input/trigger/value"},
    {"/user/hand/right/input/thumbstick/y", "/user/hand/right/input/joystick/x"},
    {"/user/hand/right/input/trigger/value", "/user/hand/right/input/joystick/y"},
    {"/user/hand/left/input/thumbstick/x", "/user/hand/left/input/trigger/value"},
    {"/user/hand/left/input/thumbstick/y", "/user/hand/left/input/joystick/x"},
    {"/user/hand/left/input/trigger/value", "/user/hand/left/input/joystick/y"},
};

// IVRPaths_002's StringToHandle, counted in its vtable (openvr.h: ReadPathBatch, WritePathBatch, StringToHandle)
enum { SLOT_PATH_HANDLE = 2 };
typedef int (*path_handle_t)(void *self, uint64_t *handle, const char *path);
static path_handle_t real_path_handle;
static void *paths_vtable_copy[2 + NSLOTS];

static int input_path(void *self, uint64_t *handle, const char *path)
{
	for (unsigned i = 0; path && i < sizeof(input_paths) / sizeof(input_paths[0]); i++)
		if (!strcmp(path, input_paths[i].frame)) {
			int r = real_path_handle(self, handle, input_paths[i].touch);
			// vrlink asks again for some paths every frame: logged once each
			static bool logged[sizeof(input_paths) / sizeof(input_paths[0])];
			if (!logged[i]) {
				logged[i] = true;
				fprintf(stderr, "quest1_v4l2: vrlink: %s read from %s (error %d)\n", path, input_paths[i].touch, r);
			}
			return r;
		}
	return real_path_handle(self, handle, path);
}

// vrlink makes its network and decoding threads SCHED_FIFO 80 (as on the Frame). Steam's processes may only go up to
// RLIMIT_RTPRIO (steam.service: 40), so that failed and they stayed normal threads: they ran late while the headset
// was busy, the PC read that as a bad link ("Bad link event", ~10-70 ms) and held its encoder back, half the frames
// (2026-11-11). Here vrlink's requests are lowered to RT_MAX, below Meta's tracking and Monado (48 and up).
#define RT_MAX 40

static bool is_vrlink(void)
{
	static int v = -1;
	if (v < 0)
		v = !strcmp(program_invocation_short_name, "vrlink");
	return v;
}

EXPORT int pthread_setschedparam(pthread_t t, int policy, const struct sched_param *sp)
{
	static int (*real)(pthread_t, int, const struct sched_param *);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "pthread_setschedparam");
	struct sched_param p;
	if (is_vrlink() && (policy == SCHED_FIFO || policy == SCHED_RR) && sp->sched_priority > RT_MAX) {
		p = *sp;
		p.sched_priority = RT_MAX;
		sp = &p;
	}
	return real(t, policy, sp);
}

EXPORT int sched_setscheduler(pid_t pid, int policy, const struct sched_param *sp)
{
	static int (*real)(pid_t, int, const struct sched_param *);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "sched_setscheduler");
	struct sched_param p;
	int base = policy & ~SCHED_RESET_ON_FORK;
	if (sp && is_vrlink() && (base == SCHED_FIFO || base == SCHED_RR) && sp->sched_priority > RT_MAX) {
		p = *sp;
		p.sched_priority = RT_MAX;
		sp = &p;
	}
	return real(pid, policy, sp);
}

// Three of vrlink's threads ask for no priority: its main thread (it takes each decoded frame and submits it to
// vrcompositor), EventsThread (the link's messages) and data-loop.0 (its PipeWire sound). With the headset busy
// (Meta's tracking, SteamVR, Monado: load ~10) they waited for a CPU longer than they ran (169, 274 and 173 ms a
// second, 2026-11-11). They are made realtime here too, below vrlink's own (RT_MAX), as they come up.
// SteamVR 2.19's vrlink receives the stream in threads of its own, one a link ("RXT<address>"), which ask for nice -10
// only (setpriority, then RealtimeKit, which cannot place a thread of Steam's container). Busy, the headset left them
// waiting: their sockets' buffers filled and the kernel dropped datagrams (thousands, RcvbufErrors), and the PC saw
// "Bad link event"s and receive losses, throttled the stream, and pictures came late or not at all (a second without
// one: a black flash), worst when the dashboard opened (2026-11-17). They are made realtime like vrlink's own network
// threads in 2.17 (RT_MAX).
// Its decoder thread too (V4L2MediaThread: it takes each decoded frame from venus and queues the packets' buffers
// back), a normal thread in 2.19: with the load at ~16 a frame venus had finished waited 4.2 ms for it (p90 10 ms,
// up to 23 ms; ftrace, venus's FBD to the thread's DQBUF, 2026-11-20), 2.4 ms (p90 2.9, max 3.8) once realtime.
static const struct
{
	const char *name; //!< the thread's name, or its start when it ends with '*'
	int prio;
} rt_threads[] = {{"vrlinkrunthread", RT_MAX - 2}, {"EventsThread", RT_MAX - 2}, {"data-loop.0", RT_MAX - 4},
                  {"RXT*", RT_MAX}, {"V4L2MediaThread", RT_MAX - 1}};

static bool rt_name_is(const char *comm, const char *name)
{
	size_t n = strlen(name);
	return name[n - 1] == '*' ? !strncmp(comm, name, n - 1) : !strcmp(comm, name);
}

// The Wi-Fi's receive work runs on CPU 7 (its interrupts, ksoftirqd/7: device/holo-cpuset.sh), a normal thread that a
// realtime one on that CPU delays for as long as it runs; meanwhile the radio drops what its receive rings cannot hold.
// So vrlink's realtime threads (ours above and the ones it makes itself) leave CPU 7, as q1-cpuset does for the other
// processes every 30 s: here at once, since vrlink's threads come with each stream (2026-12-05, docs/streaming.md).
#define WIFI_CPU 7

static void rt_off_wifi_cpu(pid_t tid)
{
	int pol = sched_getscheduler(tid) & ~SCHED_RESET_ON_FORK;
	cpu_set_t s;
	if ((pol != SCHED_FIFO && pol != SCHED_RR) || sched_getaffinity(tid, sizeof(s), &s) < 0 || !CPU_ISSET(WIFI_CPU, &s) ||
	    CPU_COUNT(&s) < 2)
		return;
	CPU_CLR(WIFI_CPU, &s);
	sched_setaffinity(tid, sizeof(s), &s);
}

// The stream's sockets: vrlink asks for a receive buffer of ~33 ms of a 160 Mbit/s stream (its queue stopped at
// 650 KB as datagrams were dropped, 2026-11-17). Any thread that runs late longer than that lost packets. Asked
// for 8 MB here (~400 ms; net.core.rmem_max is 16 MB, device/holo-perf.sh).
#define RCVBUF_MIN (8 << 20)

EXPORT int setsockopt(int fd, int level, int name, const void *val, socklen_t len)
{
	static int (*real)(int, int, int, const void *, socklen_t);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "setsockopt");
	if (is_vrlink() && level == SOL_SOCKET && name == SO_RCVBUF && val && len == sizeof(int) &&
	    *(const int *)val < RCVBUF_MIN) {
		int big = RCVBUF_MIN;
		fprintf(stderr, "quest1_v4l2: vrlink: socket %d receive buffer %d asked, %d set\n", fd, *(const int *)val, big);
		return real(fd, level, name, &big, len);
	}
	return real(fd, level, name, val, len);
}

// vrlink's datagrams (2026-12-07, whole datagrams captured both ways on wlan0 with tools/headset-dev/udpcap.c): a u16
// sequence number, 2 zero bytes, a 32-bit check, then messages one after the other (u16 type, u16 number, u16 length,
// u16, then length bytes), several in one datagram at times (two of video; the headset's statistics, 03 07, then its
// acknowledgement, 04 0f). The check is a constant of the session XOR each little-endian 32-bit word of the datagram
// but itself, the last one padded with zeros: true for all 30,725 datagrams sent in 30 s and all 10,249 received in 4
// s, one constant both ways. The other end throws away a datagram changed without its check made again: in the first
// stream-gapless test (2026-12-07) the picture stopped at the first datagram changed. So a datagram is changed here
// only when its messages fill it exactly and the constant held for the datagram before it the same way (a client whose
// datagrams are made otherwise is left alone), and its check then takes the bits the words changed.
static uint16_t get16(const unsigned char *b) { return (uint16_t)(b[0] | b[1] << 8); }
static void put16(unsigned char *b, uint16_t v) { b[0] = (unsigned char)v, b[1] = (unsigned char)(v >> 8); }
static uint32_t get32(const unsigned char *b) { return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; }
static void put32(unsigned char *b, uint32_t v)
{
	b[0] = (unsigned char)v, b[1] = (unsigned char)(v >> 8), b[2] = (unsigned char)(v >> 16),
	b[3] = (unsigned char)(v >> 24);
}

// Eight bytes at a time (2026-12-12): byte by byte, this and gate_apply's two passes took 34 % of each of vrlink's
// receive threads (perf, a real stream on USB and Wi-Fi: each thread 60-70 % of a big core). Little-endian only, as the
// words are (aarch64).
#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "dgram_xor reads the datagram's little-endian words natively"
#endif
static uint32_t dgram_xor(const unsigned char *b, size_t len)
{
	if (len < 8) {
		uint32_t x = 0;
		for (size_t i = 0; i < len; i++)
			if (i < 4)
				x ^= (uint32_t)b[i] << (8 * i);
		return x;
	}
	uint64_t x = get32(b), w; // the first word; the second is the check itself
	size_t i = 8;
	for (; i + 8 <= len; i += 8) {
		memcpy(&w, b + i, 8);
		x ^= w;
	}
	if (i < len) { // the last words, padded with zeros
		w = 0;
		memcpy(&w, b + i, len - i);
		x ^= w;
	}
	return (uint32_t)x ^ (uint32_t)(x >> 32);
}

// Writes n bytes at b + at (never in the check, bytes 4-7) and folds what they changed into *d, the change of the
// datagram's XOR: its check then takes *d (dgram_patch_done) without the whole datagram read again.
static void dgram_patch(unsigned char *b, size_t at, const unsigned char *v, size_t n, uint32_t *d)
{
	for (size_t k = 0; k < n; k++) {
		*d ^= (uint32_t)(b[at + k] ^ v[k]) << (8 * ((at + k) & 3));
		b[at + k] = v[k];
	}
}

static void dgram_patch_done(unsigned char *b, uint32_t d)
{
	if (d)
		put32(b + 4, get32(b + 4) ^ d);
}

// True when b is one of vrlink's datagrams and its session's constant held for the one before (*key: that constant).
static bool dgram_ok(const unsigned char *b, size_t len, uint32_t *key)
{
	if (len < 16 || b[2] || b[3])
		return false;
	size_t at = 8;
	while (at + 8 <= len)
		at += 8 + (size_t)get16(b + at + 4);
	if (at != len)
		return false;
	uint32_t k = get32(b + 4) ^ dgram_xor(b, len);
	return __atomic_exchange_n(key, k, __ATOMIC_RELAXED) == k;
}

static void dgram_recheck(unsigned char *b, size_t len, uint32_t old_xor)
{
	uint32_t c = get32(b + 4) ^ old_xor ^ dgram_xor(b, len);
	b[4] = (unsigned char)c, b[5] = (unsigned char)(c >> 8), b[6] = (unsigned char)(c >> 16),
	b[7] = (unsigned char)(c >> 24);
}

// The video frames vrlink sees: whole ones only, numbered without gaps (2026-12-07/08, docs/streaming.md "Why a stall
// lasts seconds" and "A gate for whole frames").
// A frame of video is one message number (header bytes 10-11) over many datagrams: its header (05 02, packet 0, whose
// data holds the frame's size at +8), its data (05 03, packets 0..N-1 of 1 KB, N = size / 1 KB rounded up, sent
// 8-interleaved), after each 64 data packets their parity (05 03 from 0x800, 2 per 8 data packets) and a header (05
// 02, packet 1, 2...): so its last header, packet ceil(N / 64), comes after all of it (65,402 whole frames of 65,420 in
// three captures, two of VRChat; the others had lost that last header). vrlink 2.19.3 falls into a loop of resets
// from three things, all seen in the table test with a lagging game (tools/headset-dev/lagvr.cpp):
// - a gap in the numbers: the PC drops the frames it had numbered and not sent when it resets its stream
//   (SVLFEC::ReportStreamReset, at each reset vrlink asks for: the counter at +32 of its 03 01 message, the PC's
//   "wgpReset:N"), and vrlink asks for them ("retransmit request for unknown message" on the PC, ~5,000 a minute),
//   ends the stream 5 frames on ("Received frame outside of backtrack window", 0x58440) and asks for a reset again;
// - a frame cut short: the PC stops sending a frame (its reset, its throttle) after its header announced its size;
//   vrlink asks for the rest, and past 512 missing packets ends the stream ("too many packets were missing even to
//   retransmit. Aborting stream.", 0x578b0), again for the same frame every ~0.5 s;
// - a frame still arriving (encoded slowly, sent as it goes): vrlink asks for packets not made yet, and the PC, its
//   history 16 messages deep (slot = number & 15, 0x180a7fb1a), answers "unknown" once it numbered 16 more.
// So each frame is held here until all its data came (or its last header: it was all sent, vrlink recovers what was
// lost on the air with the parity, or asks for it while the PC still has it), and only then handed to vrlink, numbered
// right after the last frame handed on. A frame cut short (the next one starts while its data is missing and its last
// header never came, or nothing more for 400 ms), or a gap in the numbers, ends that: the frames after it are dropped
// until a keyframe (HEVC VPS/IRAP, decided on its first data packet), which is numbered right after the last frame
// handed on. A keyframe comes only when one is asked for, so unless vrlink just asked for a reset, one is asked for
// here by adding 1 to the counter of vrlink's next 03 01 message (the PC never sends the counter back), and again
// every 250 ms while none comes. vrlink never sees a gap, a part of a frame, or a P frame whose references it lacks
// (the first try, numbering every frame after a gap on, fed venus such frames and the headset stopped answering).
// The numbers vrlink sends back are turned back into the PC's: the retransmit request's (04 05, +2) and the
// acknowledgement's (04 0f: +2 the last frame decoded, +6 the last received whole, +16 and +24 the last ones shown;
// found by matching every field of the headset's messages against the numbers received). The numbering starts again
// with each session (a new check constant). The PC's frame number in the header's data (+32) is left as it is
// (vrlink's order checks use the message number, 0x58434).
// The PC's time in the header (05 02 data +0, us, driver_vrlink 0x180a7e300) never jumps by more than VNUM_TJUMP from
// one frame handed on to the next: vrlink's link layer (0x5da70, the time read by 0x4a9a8) throws away every datagram
// of a link whose last header time is more than 0.5 s from the last header it accepted, and takes a new reference only
// after 0.5 s with nothing accepted. After a cut the keyframe's time was 0.6-0.9 s past the last frame handed on (the
// frames between dropped here, the PC's own pause), the audio kept the link layer from taking a new reference, and
// everything after the keyframe's header, audio too, was thrown away for 0.5 s; it then started again in the middle of
// a frame, which vrlink took for a frame lost ("entirely dropped"), reset its decoder and dropped all video for 0.5 s
// more (2026-12-08, tools/headset-dev/vrlink-watch.patch: 1.3-1.7 s without a picture after cuts of 150-480 ms, the
// keyframe in vrlink's receive slots only 510-515 ms after it was handed on). (A game's own freeze makes no such jump:
// SteamVR on the PC goes on sending frames; lagvr's freezes of 1.2-1.7 s gave none.) So a jump is taken out of the
// time of the frame after it (an offset, the same for
// all the frame's headers), and the offset goes back to 0 over the next frames, each frame's time at most VNUM_TBACK
// past the last one's. The offset must not stay: vrlink also takes the time for its link's delay (0x4ac84, the PC's
// time made local by 0x5efd0), and with every frame 0.6 s older than it was vrlink decoded the frames and showed none
// for 13-17 s at a time (same day, same test).
#define VNUM_TJUMP 400000 // (us) a step in the times larger than this is taken out
#define VNUM_TSTEP 20000 // what it becomes
#define VNUM_TBACK 350000 // the largest step while the offset goes back to 0
#define VNUM_MAP 256 // frames remembered both ways for the acknowledgements, ~3.5 s at 72 fps
#define VNUM_LATE 1024 // further behind the newest number than this: a stream numbered anew
#define GATE_FRAMES 64 // frames followed at once
// datagrams held at most: ~4 MB of the PC's ~1040-byte datagrams, two keyframes of a heavy game (1536 until
// 2026-12-18: quest1_gate_pool.h)
#define GATE_HELD 4096
#define GATE_MAXPKT 2048 // data packets of a frame at most (0x800: parity from there)
// The PC's link pauses (2026-12-14, read in driver_vrlink of SteamVR 2.19.7 and measured on the table with lagvr made
// to swing between 72 and 4-25 fps, the user's case): the PC queues its datagrams in a ring per link that a thread
// sends with a non-blocking sendto (0x180a63e70). On WSAEWOULDBLOCK it waits for FD_WRITE; on any other error (the
// burst of big frames after a low frame rate fills Windows' send queue) it keeps the datagram and waits for a "kick"
// (0x180a63720), which only the link manager's tick gives, every 500 ms (0x180a6b927, with the link probes, and the
// entries older than 1 s thrown away). Until then nothing goes out, audio included: the headset got one probe, then
// 30-70 ms later a burst of 1,100-1,400 datagrams, every 505 ms (its kernel's counters), for up to 27 s.
// A frame caught in such a pause comes whole once the tick sends it: a frame with nothing more for this long is cut
// short (above one pause, under the 1.5 s after which the PC has thrown its datagrams away). It was 400 ms (the PC's
// throttle holds its sending up to 300 ms): the pauses of ~475 ms made the gate drop a frame 72 ms before the rest of
// it came, and ask for a keyframe.
#define GATE_STUCK_NS 1200000000ull
// once the next frame started, a frame with nothing more for this long is cut short (with the USB link up the PC sends
// over both links, so a frame's last datagrams can come after the next one's first)
#define GATE_GRACE_NS 30000000ull
// While a keyframe is awaited, one is asked for again only this long after the last ask. An ask cannot be lost (the
// counter goes with every 03 01 message, many a second), and every one the PC sees is a reset: it drops the frames it
// queued, the keyframe of the ask before included, and the frame it is sending is cut short. Asked again every 250 ms
// (until 2026-12-13), the keyframe came after 575 ms (the PC throttled), the resets of the two asks after it cut a frame
// short ~0.4 s on, which made a new wait and new asks: worn in VRChat, 57 resets in 15 s and no picture for 10 s at a
// time until vrlink gave up ("Timed out getting information from the server"); on the table (lagvr just after a Steam
// start), 169 resets in 4 min and gaps of up to 7 s.
// 2 s since 2026-12-14 (1 s before): after a link pause the keyframe comes behind what the PC queued before its reset,
// up to ~1.5 s later, and every ask resets the PC's count of frames not acknowledged (driver_vrlink 0x180a797b0 gives
// 0 while the last acknowledged frame is -1 or -2), which is what makes it throttle and lower its bitrate: asked every
// second, the PC never throttled (0 throttles in the 5 min table run with the link pauses above, 60 resets) and kept
// sending 72 big frames a second into a link that moved ~1.3 MB per 500 ms. For the same reason the gate no longer asks
// again when 12 frames came after an ask with no keyframe: in a link pause they are frames the PC queued before it.
#define GATE_ASK_NS 2000000000ull
// A keyframe awaited this long: the gate lets go (vnum_restart) and hands the frames on as they come, numbered as the
// PC numbers them; vrlink sees one jump, resets its stream itself and waits for the keyframe, as it did before the
// gate. 2026-12-13, worn in VRChat with the USB cable in: the gate waited 14 s with the PC making a keyframe every
// second and the audio coming without a gap, saw neither a keyframe nor 12 other frames start, and vrlink, handed no
// frame for 15 s, quit ("Timed out getting information from the server"). Why the gate saw nothing is not known yet
// (the diagnostics below are for it); this bounds what it costs to a few seconds. 4.5 s since 2026-12-14 (3 s before):
// after the ask again at 2 s, its keyframe may come ~1.5 s later (above).
#define GATE_GIVEUP_NS 4500000000ull
// a gap this long after vrlink's own reset request is that reset's (one came ~400 ms on, the PC sending nothing)
#define VNUM_ARMED_NS 1000000000ull

enum { VN_FREE, VN_PASS, VN_DROP, VN_WAIT, VN_HELD };

static pthread_mutex_t vnum_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t vnum_key_in, vnum_key_out, vnum_session;
static bool vnum_started, vnum_need_key, vnum_armed, vnum_reset_seen, vnum_bump_want;
static uint64_t vnum_armed_at, vnum_ask_at, vnum_need_since;
static unsigned vnum_giveups;
// What comes while a keyframe is awaited, per receiving socket, logged each second of a wait past 1 s (2026-12-13):
// video datagrams, those whose check or layout vrlink's own rules refuse (handed on untouched, as they always were),
// and of the video messages the gate read: frame headers, data packets, first data packets, parity, new frames, and
// messages of a frame the gate was done with.
enum { VD_DG, VD_BAD, VD_HDR, VD_DATA, VD_DATA0, VD_PAR, VD_NEWF, VD_DONE, VD_N };
static unsigned vdiag[2][VD_N];
static int vdiag_fd[2] = {-1, -1}, vdiag_cur;
static uint64_t vdiag_at;
static unsigned vdiag_lines;

static int vdiag_slot(int fd)
{
	for (int i = 0; i < 2; i++)
		if (vdiag_fd[i] == fd)
			return i;
	for (int i = 0; i < 2; i++)
		if (vdiag_fd[i] < 0)
			return vdiag_fd[i] = fd, i;
	return 1;
}

static void vdiag_tick(uint64_t now)
{
	if (!vnum_need_key || now - vnum_need_since < 1000000000ull || now - vdiag_at < 1000000000ull)
		return;
	vdiag_at = now;
	if (vdiag_lines++ < 40)
		for (int i = 0; i < 2; i++)
			if (vdiag_fd[i] >= 0)
				fprintf(stderr,
				        "quest1_v4l2: vrlink: waiting %llu ms for a keyframe, socket %d: %u video datagrams (%u refused by "
				        "the check), headers %u, data %u (first ones %u), parity %u, new frames %u, of frames done %u\n",
				        (unsigned long long)(now - vnum_need_since) / 1000000, vdiag_fd[i], vdiag[i][VD_DG],
				        vdiag[i][VD_BAD], vdiag[i][VD_HDR], vdiag[i][VD_DATA], vdiag[i][VD_DATA0], vdiag[i][VD_PAR],
				        vdiag[i][VD_NEWF], vdiag[i][VD_DONE]);
	memset(vdiag, 0, sizeof(vdiag));
}
// The newest frame the gate is done with (handed on or dropped), and the last one acknowledged for vrlink while a
// keyframe is awaited (dgram_out)
static uint16_t vnum_done_pc, vnum_acked_pc;
static bool vnum_done_set;
// vnum_floor: the frames up to it are dropped (the ones before the keyframe that ended the last wait)
// vnum_key_from: while a keyframe is awaited, the first frame that waits for it (the ones before go their way)
static uint16_t vnum_offset, vnum_floor, vnum_last_ours, vnum_newest, vnum_reset_count, vnum_bump, vnum_key_from;
static unsigned vnum_short, vnum_cut, vnum_gaps, vnum_keys, vnum_late, vnum_asked, vnum_resets, vnum_overflow, vnum_tjumps;
// the offset added to the header times, the last time handed on (with it), the PC's own
static uint32_t vnum_toff, vnum_last_t, vnum_last_pc_t;
static bool vnum_have_t;
static struct
{
	uint16_t ours, pc;
	bool set;
} vnum_by_ours[VNUM_MAP];

static struct gframe
{
	uint16_t pc, ours; // ours: the number vrlink got it as, once handed on
	uint8_t state; // VN_FREE, VN_WAIT (held), VN_PASS, VN_DROP
	bool h0, decided, key, have_t;
	uint16_t n, have, parity, header_max;
	// Of a frame handed on before all its data came (all sent, its last header in): its data and parity by receiving
	// socket (vdiag's slots), before and after it was handed on, logged when its slot is taken again. vrlink then aborted
	// its stream on such frames, "too many packets were missing even to retransmit" (2026-12-18, worn, VRChat, both links),
	// with nothing dropped by the headset's sockets or network drivers: this tells which link the missing data was on.
	// The same for a frame cut short (dropped): whether what was missing came after all, and on which link.
	uint16_t by_sock[2], late_sock[2];
	bool short_rel, cut;
	uint32_t t, toff; // the PC's time in its header, the offset added to it once handed on
	uint64_t first_ns, last_ns;
	int head, tail; // its held datagrams, oldest first (gate_held indices, -1: none)
	uint32_t bits[GATE_MAXPKT / 32];
} gate_frames[GATE_FRAMES];

// Held datagrams: a frame's own list while it waits, then the list of those handed on, oldest first.
static struct gheld
{
	int next, fd;
	uint16_t len, pc;
	socklen_t fl;
	struct sockaddr_storage from;
	unsigned char data[1500];
} gate_held[GATE_HELD];
static int gate_out_head = -1, gate_out_tail = -1;
static int gate_link[GATE_HELD];
static struct q1_pool gate_pool;
static bool gate_ready;

static uint64_t vnum_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static bool is_video(const unsigned char *m) { return m[0] == 0x05 && (m[1] == 0x02 || m[1] == 0x03); }

// A keyframe: the first picture slice in the frame's first data packet is an IRAP one (HEVC 16-21; H.264 IDR, 5).
// Parameter sets do not make one: the PC sends them before P frames too (2026-12-08: after each cut, 15-22 KB frames
// that began with VPS/SPS/PPS and went on with a P slice were taken for keyframes, and vrlink's decoder showed nothing
// until the PC's next IRAP, ~0.5 s later). If no slice starts in the packet, the parameter sets decide.
static bool starts_keyframe(const unsigned char *p, size_t n)
{
	bool hevc = false, first = true, sets = false;
	for (size_t i = 0; i + 4 < n; i++) {
		if (p[i] || p[i + 1] || p[i + 2] != 1)
			continue;
		unsigned b = p[i + 3], t;
		if (first) // the first NAL unit tells the codec: HEVC's two-byte header, layer 0
			hevc = !(b & 0x81) && p[i + 4] == 1;
		first = false;
		if (hevc) {
			t = (b >> 1) & 0x3f;
			if (t < 32)
				return t >= 16 && t <= 21;
			sets |= t >= 32 && t <= 34;
		} else {
			t = b & 0x1f;
			if (t >= 1 && t <= 5)
				return t == 5;
			sets |= t == 7 || t == 8;
		}
		i += 3;
	}
	return sets;
}

// Called with vnum_lock held, as are all the gate's functions below.
static void gate_init(void)
{
	if (gate_ready)
		return;
	gate_ready = true;
	for (unsigned i = 0; i < GATE_FRAMES; i++)
		gate_frames[i].head = gate_frames[i].tail = -1;
	q1_pool_init(&gate_pool, gate_link, GATE_HELD);
}

static void gate_free_list(int i)
{
	while (i >= 0) {
		int next = gate_held[i].next;
		q1_pool_give(&gate_pool, i);
		i = next;
	}
}

// A datagram the gate does not hand on is never taken away from vrlink: its link layer puts the datagrams back in the
// order of their sequence numbers (bytes 0-1; 0x5da70, 0x5d6c8), and takes a missing one for a loss on the air. It then
// holds every later datagram back, waiting for it, and the frames behind went to its decoder only ~0.5 s later, after
// its frame skip and backtrack reset (2026-12-08: the PC's cuts made on the table, 7 of 8 keyframes after a cut never
// submitted, 400-640 ms without a picture, no retransmit asked for; the night's last stall and the user's in VRChat
// were the same). So its video messages are made into a copy of a data packet vrlink already has (the frame handed on
// last, its first data packet: it counts it as a duplicate, 0x57fec) and it goes on with its sequence number.
static bool vnum_handed; // a frame was handed on in this session
static uint16_t vnum_blank_idx; // a data packet of the frame handed on last (vnum_last_ours)

static bool gate_blank(unsigned char *b, size_t len)
{
	if (!vnum_handed)
		return false;
	uint32_t x = dgram_xor(b, len);
	for (size_t at = 8; at + 8 <= len; at += 8 + (size_t)get16(b + at + 4)) {
		if (!is_video(b + at))
			continue;
		b[at + 1] = 0x03;
		put16(b + at + 2, vnum_last_ours);
		put16(b + at + 6, vnum_blank_idx);
	}
	dgram_recheck(b, len, x);
	return true;
}

// A frame dropped: its held datagrams go to vrlink as copies (gate_blank), behind those queued.
// The gate is done with frame pc (handed on or dropped).
static void vnum_done(uint16_t pc)
{
	if (!vnum_done_set || (int16_t)(pc - vnum_done_pc) > 0)
		vnum_done_pc = pc, vnum_done_set = true;
}

static void gate_drop(struct gframe *f)
{
	vnum_done(f->pc);
	int i = f->head;
	f->head = f->tail = -1;
	f->state = VN_DROP;
	if (i < 0)
		return;
	if (!vnum_handed) {
		gate_free_list(i);
		return;
	}
	if (gate_out_tail >= 0)
		gate_held[gate_out_tail].next = i;
	else
		gate_out_head = i;
	for (;; i = gate_held[i].next) {
		gate_blank(gate_held[i].data, gate_held[i].len);
		if (gate_held[i].next < 0)
			break;
	}
	gate_out_tail = i;
}

// A keyframe asked of the PC with vrlink's next 03 01 message.
static void vnum_ask_keyframe(uint64_t now);

// While a keyframe is awaited: asked for again once GATE_ASK_NS passed since the last ask.
static void vnum_restart(void);

static void vnum_ask_again(uint64_t now)
{
	vdiag_tick(now);
	if (vnum_need_key && now - vnum_need_since > GATE_GIVEUP_NS) {
		if (vnum_giveups++ < 20)
			fprintf(stderr, "quest1_v4l2: vrlink: no keyframe for %llu ms: the gate lets go, frames handed on as they "
			                "come\n", (unsigned long long)(now - vnum_need_since) / 1000000);
		vnum_restart();
		return;
	}
	if (vnum_need_key && now - vnum_ask_at > GATE_ASK_NS)
		vnum_ask_keyframe(now);
}

static void vnum_ask_keyframe(uint64_t now)
{
	vnum_bump_want = true;
	vnum_ask_at = now;
	// the reset it makes cuts the PC's sending short: the gap or cut that follows is that reset's, as for vrlink's own
	vnum_armed = true;
	vnum_armed_at = now;
	if (vnum_asked++ < 50)
		fprintf(stderr, "quest1_v4l2: vrlink: a keyframe asked of the PC after video message %u\n", vnum_newest);
}

static void gate_drop_older(uint16_t pc);

// While a keyframe is awaited, a frame whose first data packet came: the keyframe, numbered right after the last frame
// handed on (the frames before it dropped), or a frame to drop.
static void gate_decide(struct gframe *f, uint64_t now)
{
	if (!f->key) {
		gate_drop(f); // a P frame whose references vrlink will not have
		return;
	}
	vnum_offset = (uint16_t)(f->pc - (uint16_t)(vnum_last_ours + 1));
	vnum_floor = (uint16_t)(f->pc - 1);
	vnum_need_key = false;
	gate_drop_older(f->pc);
	if (vnum_keys++ < 50)
		fprintf(stderr, "quest1_v4l2: vrlink: keyframe %u handed on as %u, %llu ms after the wait began\n", f->pc,
		        (uint16_t)(f->pc - vnum_offset), (unsigned long long)(now - vnum_need_since) / 1000000);
}

// The frames from from_pc on wait for a keyframe: the frame before was cut short, or numbers are missing.
static void vnum_wait_key(uint64_t now, uint16_t from_pc)
{
	if (vnum_need_key) {
		if ((int16_t)(from_pc - vnum_key_from) >= 0)
			return;
		vnum_key_from = from_pc; // an older frame cut short: the ones after it wait too
	} else {
		vnum_need_key = true;
		vnum_key_from = from_pc;
		vnum_need_since = now;
		memset(vdiag, 0, sizeof(vdiag));
		vdiag_at = now;
		const bool armed = vnum_armed && now - vnum_armed_at < VNUM_ARMED_NS;
		vnum_armed = false;
		if (armed)
			vnum_ask_at = now; // a reset was asked for already (by vrlink, or here): its keyframe comes
		else
			vnum_ask_keyframe(now);
	}
	// the frames already waiting whose first data packet came, oldest first
	for (uint16_t d = GATE_FRAMES - 1; d >= 1 && vnum_need_key; d--) {
		uint16_t pc = (uint16_t)(vnum_newest - d + 1);
		struct gframe *f = &gate_frames[pc % GATE_FRAMES];
		if (f->pc == pc && f->state == VN_WAIT && f->decided && (int16_t)(pc - vnum_key_from) >= 0)
			gate_decide(f, now);
	}
}

static void vnum_restart(void)
{
	for (unsigned i = 0; i < GATE_FRAMES; i++) {
		gate_free_list(gate_frames[i].head);
		memset(&gate_frames[i], 0, sizeof(gate_frames[i]));
		gate_frames[i].head = gate_frames[i].tail = -1;
	}
	memset(vnum_by_ours, 0, sizeof(vnum_by_ours));
	vnum_started = vnum_need_key = vnum_armed = vnum_handed = vnum_have_t = vnum_done_set = false;
	vnum_toff = 0;
}

static bool gate_apply(unsigned char *b, size_t len);

// Hands a frame on: numbered right after the last one, its held datagrams queued for vrlink.
static void gate_release(struct gframe *f)
{
	uint16_t ours = (uint16_t)(f->pc - vnum_offset);
	vnum_done(f->pc);
	f->state = VN_PASS;
	f->ours = ours;
	vnum_last_ours = ours;
	vnum_handed = true;
	vnum_blank_idx = 0;
	for (unsigned w = 0; w < GATE_MAXPKT / 32; w++)
		if (f->bits[w]) {
			vnum_blank_idx = (uint16_t)(w * 32 + __builtin_ctz(f->bits[w]));
			break;
		}
	if (f->have_t) {
		int32_t off = (int32_t)vnum_toff, d = (int32_t)(f->t - vnum_last_pc_t); // d: the step in the PC's times
		if (vnum_have_t && (d > VNUM_TJUMP || d < -VNUM_TJUMP)) {
			off = (int32_t)(vnum_last_t + VNUM_TSTEP - f->t);
			if (vnum_tjumps++ < 50)
				fprintf(stderr, "quest1_v4l2: vrlink: header time of video message %u (as %u) %d ms after the last one, "
				                "taken out\n",
				        f->pc, ours, d / 1000);
		} else if (off) {
			int32_t room = VNUM_TBACK - d; // back to 0 by this much at most
			if (room > 0)
				off = off < 0 ? (off + room > 0 ? 0 : off + room) : (off - room < 0 ? 0 : off - room);
		}
		vnum_toff = (uint32_t)off;
		vnum_last_t = f->t + vnum_toff;
		vnum_last_pc_t = f->t;
		vnum_have_t = true;
	}
	f->toff = vnum_toff;
	unsigned o = ours % VNUM_MAP;
	vnum_by_ours[o].ours = ours, vnum_by_ours[o].pc = f->pc, vnum_by_ours[o].set = true;
	for (int i = f->head; i >= 0; i = gate_held[i].next)
		gate_apply(gate_held[i].data, gate_held[i].len);
	if (f->head >= 0) {
		if (gate_out_tail >= 0)
			gate_held[gate_out_tail].next = f->head;
		else
			gate_out_head = f->head;
		gate_out_tail = f->tail;
	}
	f->head = f->tail = -1;
}

// A frame that waits: handed on if whole (or all sent), dropped if cut short. True if it still waits.
static bool gate_check(struct gframe *f, uint64_t now, bool next_started)
{
	if (f->state != VN_WAIT)
		return false;
	bool all_sent = f->h0 && f->header_max >= (f->n + 63) / 64 && f->header_max > 0;
	bool over = (next_started && now - f->last_ns > GATE_GRACE_NS) || now - f->last_ns > GATE_STUCK_NS;
	if (vnum_need_key && (int16_t)(f->pc - vnum_key_from) >= 0) {
		// waiting for a keyframe: this frame is not one (or its first data packet never came)
		if (over)
			gate_drop(f);
	} else if ((f->h0 && f->have >= f->n) || all_sent) {
		f->short_rel = !(f->h0 && f->have >= f->n);
		gate_release(f);
	} else if (over) {
		if (!f->have && !f->h0 && !f->parity && !f->header_max) {
			if (vnum_gaps++ < 50)
				fprintf(stderr, "quest1_v4l2: vrlink: video message %u never came\n", f->pc);
		} else if (vnum_cut++ < 50) {
			fprintf(stderr, "quest1_v4l2: vrlink: video message %u cut short (%u of %u data packets, header %s), "
			                "dropped\n",
			        f->pc, f->have, f->n, f->h0 ? "in" : "missing");
		}
		f->short_rel = f->cut = true;
		gate_drop(f);
		vnum_wait_key(now, (uint16_t)(f->pc + 1));
	}
	return f->state == VN_WAIT;
}

static void gate_drop_older(uint16_t pc)
{
	for (unsigned i = 0; i < GATE_FRAMES; i++)
		if (gate_frames[i].state == VN_WAIT && (int16_t)(gate_frames[i].pc - pc) < 0)
			gate_drop(&gate_frames[i]);
}

// The frames that wait, oldest first: handed on in order, a frame still waiting holding the ones after it.
static void gate_check_all(uint64_t now)
{
	for (uint16_t d = GATE_FRAMES - 1; d >= 1; d--) {
		uint16_t pc = (uint16_t)(vnum_newest - d + 1);
		struct gframe *f = &gate_frames[pc % GATE_FRAMES];
		if (f->pc == pc && f->state == VN_WAIT && gate_check(f, now, pc != vnum_newest))
			return;
	}
}

// One video message: what it says of its frame. Returns the frame, or NULL to drop the datagram.
static struct gframe *gate_msg(const unsigned char *m, size_t room, uint64_t now)
{
	uint16_t pc = get16(m + 2), idx = get16(m + 6);
	struct gframe *f = &gate_frames[pc % GATE_FRAMES];
	if (vnum_started && (int16_t)(pc - vnum_newest) < -VNUM_LATE)
		vnum_restart(); // far behind: a stream numbered anew
	if (!vnum_started) {
		vnum_started = true;
		vnum_offset = 0;
		vnum_floor = vnum_last_ours = vnum_newest = (uint16_t)(pc - 1);
	}
	if (f->state == VN_FREE || f->pc != pc) {
		if ((int16_t)(pc - vnum_newest) <= 0 || (int16_t)(pc - vnum_floor) <= 0) {
			// a frame never seen and older than the newest: its place is taken
			if (vnum_late++ < 20)
				fprintf(stderr, "quest1_v4l2: vrlink: video message %u came after %u, dropped\n", pc, vnum_newest);
			return NULL;
		}
		if ((int16_t)(pc - vnum_newest) > GATE_FRAMES / 2) {
			if (vnum_gaps++ < 50)
				fprintf(stderr, "quest1_v4l2: vrlink: video messages %u-%u never came\n",
				        (uint16_t)(vnum_newest + 1), (uint16_t)(pc - 1));
			vnum_wait_key(now, pc);
		} else {
			// the numbers skipped wait like frames with nothing yet: one may come late (from the other link), or be
			// cut short with nothing
			for (uint16_t m = (uint16_t)(vnum_newest + 1); m != pc; m++) {
				struct gframe *g = &gate_frames[m % GATE_FRAMES];
				gate_free_list(g->head);
				memset(g, 0, sizeof(*g));
				g->pc = m;
				g->state = VN_WAIT;
				g->head = g->tail = -1;
				g->first_ns = g->last_ns = now;
			}
		}
		if (f->short_rel && vnum_short++ < 60)
			fprintf(stderr,
			        "quest1_v4l2: vrlink: video message %u was %s with %u of %u data packets (parity %u): by socket "
			        "%d %u + %d %u, then came %u + %u more\n",
			        f->pc, f->cut ? "cut short" : "handed on", f->have, f->n, f->parity, vdiag_fd[0], f->by_sock[0], vdiag_fd[1], f->by_sock[1], f->late_sock[0],
			        f->late_sock[1]);
		gate_free_list(f->head);
		memset(f, 0, sizeof(*f));
		f->pc = pc;
		f->state = VN_WAIT;
		f->head = f->tail = -1;
		f->first_ns = now;
		vnum_newest = pc;
		vdiag[vdiag_cur][VD_NEWF]++;
		// The floor only matters for the frames just before a keyframe: it follows the newest number at VNUM_LATE.
		// Left where it was, the 16-bit comparison above took every new frame for an older one 32768 frames later
		// (2026-12-08: the stream died 7 min 23 s after the last keyframe awaited, vrlink "Timed out getting
		// information from the server"; a stream with no cut at all dies the same way, its floor set at its start).
		if ((uint16_t)(vnum_newest - vnum_floor) > VNUM_LATE)
			vnum_floor = (uint16_t)(vnum_newest - VNUM_LATE);
	}
	if (f->state != VN_WAIT) {
		vdiag[vdiag_cur][VD_DONE]++;
		if (f->short_rel && m[1] != 0x02 && f->late_sock[vdiag_cur & 1] < 0xffff)
			f->late_sock[vdiag_cur & 1]++;
		return f;
	}
	f->last_ns = now;
	vdiag[vdiag_cur][m[1] == 0x02 ? VD_HDR : idx < GATE_MAXPKT ? (idx ? VD_DATA : VD_DATA0) : VD_PAR]++;
	if (m[1] == 0x02) {
		if (room >= 4 && !f->have_t)
			f->t = get32(m + 8), f->have_t = true;
		if (idx == 0 && room >= 12 && !f->h0) {
			uint32_t size = get32(m + 16);
			f->h0 = true;
			f->n = (uint16_t)(size + 1023 > (uint32_t)GATE_MAXPKT * 1024 ? GATE_MAXPKT : (size + 1023) >> 10);
		} else if (idx > f->header_max) {
			f->header_max = idx; // a header after each 64 data packets and their parity
		}
	} else if (idx < GATE_MAXPKT) {
		if (f->by_sock[vdiag_cur & 1] < 0xffff)
			f->by_sock[vdiag_cur & 1]++;
		if (!(f->bits[idx / 32] & (1u << (idx % 32)))) {
			f->bits[idx / 32] |= 1u << (idx % 32);
			f->have++;
		}
		if (idx == 0 && !f->decided) {
			f->decided = true;
			f->key = starts_keyframe(m + 8, room);
			if (vnum_need_key && (int16_t)(pc - vnum_key_from) >= 0)
				gate_decide(f, now);
		}
	} else {
		f->parity++;
		if (f->by_sock[vdiag_cur & 1] < 0xffff)
			f->by_sock[vdiag_cur & 1]++;
	}
	return f;
}

// Renumbers a datagram of frames handed on, each with the number vrlink got it as (its late parity, its last headers,
// what the PC sends again when vrlink asks: the offset may have changed since). False if one of its frames is not
// known any more.
static bool gate_apply(unsigned char *b, size_t len)
{
	for (size_t at = 8; at + 8 <= len; at += 8 + (size_t)get16(b + at + 4)) {
		uint16_t pc = get16(b + at + 2);
		if (is_video(b + at) && (gate_frames[pc % GATE_FRAMES].pc != pc || gate_frames[pc % GATE_FRAMES].state != VN_PASS))
			return false;
	}
	uint32_t d = 0;
	for (size_t at = 8; at + 8 <= len; at += 8 + (size_t)get16(b + at + 4)) {
		if (!is_video(b + at))
			continue;
		struct gframe *f = &gate_frames[get16(b + at + 2) % GATE_FRAMES];
		unsigned char v[4];
		if (f->ours != f->pc) {
			put16(v, f->ours);
			dgram_patch(b, at + 2, v, 2, &d);
		}
		if (b[at + 1] == 0x02 && f->toff && get16(b + at + 4) >= 4 && at + 12 <= len) {
			put32(v, get32(b + at + 8) + f->toff);
			dgram_patch(b, at + 8, v, 4, &d);
		}
	}
	dgram_patch_done(b, d);
	return true;
}

// The oldest datagram handed on for fd, into buf: its length, or 0.
static ssize_t hold_take(int fd, void *buf, size_t len, struct sockaddr *from, socklen_t *fl)
{
	ssize_t got = 0;
	pthread_mutex_lock(&vnum_lock);
	vnum_ask_again(vnum_ns());
	int prev = -1;
	for (int i = gate_out_head; i >= 0; prev = i, i = gate_held[i].next) {
		struct gheld *h = &gate_held[i];
		if (h->fd != fd)
			continue;
		if (h->len <= len) {
			memcpy(buf, h->data, h->len);
			got = h->len;
			if (from && fl) {
				socklen_t n = h->fl < *fl ? h->fl : *fl;
				memcpy(from, &h->from, n);
				*fl = h->fl;
			}
		}
		if (prev >= 0)
			gate_held[prev].next = h->next;
		else
			gate_out_head = h->next;
		if (gate_out_tail == i)
			gate_out_tail = prev;
		q1_pool_give(&gate_pool, i);
		break;
	}
	pthread_mutex_unlock(&vnum_lock);
	return got;
}

// A socket closed (from the shim's close()): the datagrams handed on for it and never taken leave the queue. They held
// slots of gate_held for good, kept every later datagram queued behind them, and would have gone to the next socket
// given the same number (2026-12-12 review).
void q1vr_fd_closed(int fd)
{
	if (__atomic_load_n(&gate_out_head, __ATOMIC_RELAXED) < 0) // (a hint: rechecked under the lock)
		return;
	pthread_mutex_lock(&vnum_lock);
	int prev = -1, dropped = 0;
	for (int i = gate_out_head; i >= 0;) {
		int next = gate_held[i].next;
		if (gate_held[i].fd == fd) {
			if (prev >= 0)
				gate_held[prev].next = next;
			else
				gate_out_head = next;
			if (gate_out_tail == i)
				gate_out_tail = prev;
			q1_pool_give(&gate_pool, i);
			dropped++;
		} else {
			prev = i;
		}
		i = next;
	}
	pthread_mutex_unlock(&vnum_lock);
	if (dropped)
		fprintf(stderr, "quest1_v4l2: vrlink: gate: socket %d closed with %d datagrams queued for it: dropped\n", fd,
		        dropped);
}

// The pool ran out (with vnum_lock held): what held it, to tell a slow reader (datagrams queued for vrlink) from frames
// waiting for their missing datagrams, and which socket.
static void gate_census(uint16_t pc, size_t len)
{
	int waiting = 0, in_frames = 0, queued[2] = {0, 0}, other = 0;
	for (unsigned i = 0; i < GATE_FRAMES; i++)
		if (gate_frames[i].state == VN_WAIT && gate_frames[i].head >= 0) {
			waiting++;
			for (int j = gate_frames[i].head; j >= 0; j = gate_held[j].next)
				in_frames++;
		}
	for (int j = gate_out_head; j >= 0; j = gate_held[j].next) {
		int s = gate_held[j].fd == vdiag_fd[0] ? 0 : gate_held[j].fd == vdiag_fd[1] ? 1 : -1;
		if (s < 0)
			other++;
		else
			queued[s]++;
	}
	fprintf(stderr,
	        "quest1_v4l2: vrlink: video message %u: no room to hold it (%zu bytes), dropped; %d of %d slots used: %d in "
	        "%d frames waiting, queued for vrlink %d (socket %d) + %d (socket %d) + %d\n",
	        pc, len, gate_pool.used, GATE_HELD, in_frames, waiting, queued[0], vdiag_fd[0], queued[1], vdiag_fd[1],
	        other);
}

// A datagram whose frame is not handed on: handed on as a copy (gate_blank), behind the datagrams queued. Returns
// VN_PASS (b changed in place), VN_HELD or VN_DROP.
static int gate_hand_blank(int fd, unsigned char *b, size_t len, const struct sockaddr *from, socklen_t fl)
{
	if (!gate_blank(b, len))
		return VN_DROP;
	if (gate_out_head < 0)
		return VN_PASS;
	int i = len <= sizeof(gate_held[0].data) ? q1_pool_take(&gate_pool) : -1;
	if (i < 0)
		return VN_DROP;
	struct gheld *h = &gate_held[i];
	h->next = -1;
	h->fd = fd;
	h->len = (uint16_t)len;
	memcpy(h->data, b, h->len);
	h->fl = from && fl <= sizeof(h->from) ? fl : 0;
	if (h->fl)
		memcpy(&h->from, from, h->fl);
	gate_held[gate_out_tail].next = i;
	gate_out_tail = i;
	return VN_HELD;
}

// A datagram vrlink just received: VN_PASS (renumbered in place, to hand on), VN_DROP, or VN_HELD (kept for later).
static void hands_in(unsigned char *b, size_t len);

static int vnum_in(int fd, unsigned char *b, size_t len, const struct sockaddr *from, socklen_t fl)
{
	const bool ok = dgram_ok(b, len, &vnum_key_in);
	if (len >= 16 && b[8] == 0x05 && (b[9] == 0x02 || b[9] == 0x03)) {
		pthread_mutex_lock(&vnum_lock);
		int sl = vdiag_slot(fd);
		vdiag[sl][VD_DG]++;
		vdiag[sl][VD_BAD] += !ok;
		vdiag_cur = sl;
		pthread_mutex_unlock(&vnum_lock);
	}
	if (!ok)
		return VN_PASS;
	uint32_t k = __atomic_load_n(&vnum_key_in, __ATOMIC_RELAXED);
	// the PC's acknowledgements of the hands' properties come in its video datagrams too (2026-12-09: the shim
	// read them only in the others, never saw one, and sent the same chunks for ever)
	hands_in(b, len);
	bool video = false;
	for (size_t at = 8; at + 8 <= len; at += 8 + (size_t)get16(b + at + 4))
		video |= is_video(b + at);
	if (!video)
		return VN_PASS;
	pthread_mutex_lock(&vnum_lock);
	gate_init();
	vdiag_cur = vdiag_slot(fd);
	if (vnum_session != k) {
		vnum_session = k; // a new constant held over two datagrams: a new session, numbered from its own start
		vnum_restart();
	}
	uint64_t now = vnum_ns();
	struct gframe *f = NULL;
	for (size_t at = 8; at + 8 <= len; at += 8 + (size_t)get16(b + at + 4)) {
		if (!is_video(b + at))
			continue;
		size_t mlen = get16(b + at + 4), room = len - at - 8;
		struct gframe *g = gate_msg(b + at, mlen < room ? mlen : room, now);
		if (!f)
			f = g; // the messages of a datagram are of one frame (14 of 10,249 datagrams held two, both of one)
	}
	int st = VN_DROP;
	if (f && f->state == VN_PASS && !gate_apply(b, len))
		f = NULL; // with a frame not known any more: dropped
	if (f && f->state == VN_PASS) {
		st = VN_PASS;
		if (gate_out_head >= 0) { // frames handed on before it go first
			st = VN_HELD;
			f = NULL;
		}
	}
	if (f && f->state == VN_WAIT) {
		int i = len <= sizeof(gate_held[0].data) ? q1_pool_take(&gate_pool) : -1; // (the PC's are under 1500 bytes)
		if (i < 0) {
			if (vnum_overflow++ < 10)
				gate_census(f->pc, len);
			gate_drop(f);
			vnum_wait_key(now, (uint16_t)(f->pc + 1));
		} else {
			struct gheld *h = &gate_held[i];
			h->next = -1;
			h->fd = fd;
			h->len = (uint16_t)len;
			h->pc = f->pc;
			memcpy(h->data, b, h->len);
			h->fl = from && fl <= sizeof(h->from) ? fl : 0;
			if (h->fl)
				memcpy(&h->from, from, h->fl);
			if (f->tail >= 0)
				gate_held[f->tail].next = i;
			else
				f->head = i;
			f->tail = i;
			st = VN_HELD;
		}
	}
	if (st == VN_HELD && gate_out_head >= 0 && !f) {
		// a datagram of a frame handed on, after others still queued: queued behind them
		int i = len <= sizeof(gate_held[0].data) ? q1_pool_take(&gate_pool) : -1;
		if (i >= 0) {
			struct gheld *h = &gate_held[i];
			h->next = -1;
			h->fd = fd;
			h->len = (uint16_t)len;
			memcpy(h->data, b, h->len);
			h->fl = from && fl <= sizeof(h->from) ? fl : 0;
			if (h->fl)
				memcpy(&h->from, from, h->fl);
			gate_held[gate_out_tail].next = i;
			gate_out_tail = i;
		} else {
			st = VN_DROP;
		}
	}
	if (st == VN_DROP)
		st = gate_hand_blank(fd, b, len, from, fl);
	gate_check_all(now);
	pthread_mutex_unlock(&vnum_lock);
	return st;
}

// 0 stays 0: what vrlink sends in a field whose queue is empty (0x453f8, 0x45420). Called with vnum_lock held.
static uint16_t vnum_to_pc(uint16_t ours)
{
	unsigned o = ours % VNUM_MAP;
	if (!ours || !vnum_started)
		return ours;
	return vnum_by_ours[o].set && vnum_by_ours[o].ours == ours ? vnum_by_ours[o].pc : (uint16_t)(ours + vnum_offset);
}

// The tracked hands to the PC (2026-12-08, docs/hand-tracking.md 16). vrlink 2.19.3 for arm64 has no hand path:
// with Meta's hand tracking on, the PC only gets the Touch controller driver_quest1 makes of each hand (its pose and
// the pinch as the trigger). The PC's driver_vrlink.dll has a hand device per side (SVLControllerHand) fed by a
// message of Valve's other clients, 03 17: 31 bones of OpenVR's hand skeleton, the pinches as bits, the tip and grip
// poses. driver_quest1 writes them per hand sample into the handviz file (handviz_shm.h, q1handviz_link); here they
// go out after vrlink's tracking message (03 01), whose entry for that hand then says "hand" (kind 1).
#define HAND_MSG_LEN 0x13b   // 8 + 0x133
#define HAND_DGRAM_MAX 1200  // the datagram with the hands stays under the link's MTU

static const struct q1handviz_shm *hands_shm;
static bool hands_on[2]; // the PC's hand device of that side took our static properties

static const struct q1handviz_shm *hands_map(void)
{
	static uint64_t tried;
	uint64_t now = vnum_ns();
	if (hands_shm || now - tried < 2000000000ull)
		return hands_shm;
	tried = now;
	int fd = open(Q1HANDVIZ_PATH, O_RDONLY | O_CLOEXEC);
	struct stat st;
	if (fd < 0)
		return NULL;
	if (fstat(fd, &st) == 0 && (size_t)st.st_size >= sizeof(struct q1handviz_shm)) {
		void *p = mmap(NULL, sizeof(struct q1handviz_shm), PROT_READ, MAP_SHARED, fd, 0);
		if (p != MAP_FAILED)
			hands_shm = p;
	}
	close(fd);
	return hands_shm;
}

// A copy of hand h's link record, false if none (no driver, a torn read, or the hand not the device).
static bool hands_read(int h, struct q1handviz_link *out)
{
	const struct q1handviz_shm *m = hands_map();
	if (!m || m->magic != Q1HANDVIZ_MAGIC)
		return false;
	for (int tries = 0; tries < 4; tries++) {
		uint32_t s = __atomic_load_n(&m->seq, __ATOMIC_ACQUIRE);
		if (s & 1)
			continue;
		memcpy(out, (const void *)&m->link[h], sizeof(*out));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&m->seq, __ATOMIC_RELAXED) == s)
			return out->active != 0;
	}
	return false;
}

// True while the driver asks for the hands mode (handviz_shm.h's request, written at its update rate; stale: no
// SteamVR).
static bool hands_mode(uint64_t now)
{
	const struct q1handviz_shm *m = hands_map();
	if (!m || m->magic != Q1HANDVIZ_MAGIC)
		return false;
	int64_t at = __atomic_load_n(&m->wantNs, __ATOMIC_RELAXED);
	return __atomic_load_n(&m->wantHands, __ATOMIC_RELAXED) == 1 && at > 0 && now - (uint64_t)at < 2000000000ull;
}

// One bone: word 0 three 10-bit positions (x lowest), v * 0.35 / 1023 - 0.175 m; word 1 the quaternion's three
// smallest components, 10 bits each (bit 9 the sign, magnitude * (sqrt(2) / 2) / 511), the dropped largest one's
// index in w,x,y,z order in bits 30-31 and the others from the highest index down in the lowest field up
// (driver_vrlink.dll's decoder, 0x180a86fb0).
static void hand_bone(unsigned char *o, const float *b)
{
	uint32_t w0 = 0, w1 = 0;
	for (int k = 0; k < 3; k++) {
		long f = lroundf((b[k] + 0.175f) * (1023.0f / 0.35f));
		w0 |= (uint32_t)(f < 0 ? 0 : f > 1023 ? 1023 : f) << (10 * k);
	}
	float q[4] = {b[4], b[5], b[6], b[7]}; // w x y z
	float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
	int big = 0;
	for (int k = 1; k < 4; k++)
		if (fabsf(q[k]) > fabsf(q[big]))
			big = k;
	float sg = (q[big] < 0 ? -1.0f : 1.0f) / (n > 1e-6f ? n : 1.0f);
	int field = 0;
	for (int k = 3; k >= 0; k--) {
		if (k == big)
			continue;
		float c = q[k] * sg;
		long mag = lroundf(fabsf(c) * (511.0f / 0.70710678f));
		uint32_t f = (uint32_t)(mag > 511 ? 511 : mag) | (c < 0 ? 0x200u : 0);
		w1 |= f << (10 * field++);
	}
	w1 |= (uint32_t)big << 30;
	put32(o, w0);
	put32(o + 4, w1);
}

static void put_floats(unsigned char *o, const float *v, int n)
{
	for (int k = 0; k < n; k++)
		memcpy(o + 4 * k, &v[k], 4); // little-endian both ends
}

// Hand h's 03 17 message at o (HAND_MSG_LEN bytes).
// o = p * c for two bones (x y z 1, w x y z): c expressed in p's parent.
static void bone_under(float *o, const float *p, const float *c)
{
	float pw = p[4], px = p[5], py = p[6], pz = p[7];
	// p's rotation applied to c's position: v + 2 q x (q x v + w v)
	float vx = c[0], vy = c[1], vz = c[2];
	float tx = py * vz - pz * vy + pw * vx, ty = pz * vx - px * vz + pw * vy, tz = px * vy - py * vx + pw * vz;
	o[0] = p[0] + vx + 2 * (py * tz - pz * ty);
	o[1] = p[1] + vy + 2 * (pz * tx - px * tz);
	o[2] = p[2] + vz + 2 * (px * ty - py * tx);
	o[3] = 1;
	float cw = c[4], cx = c[5], cy = c[6], cz = c[7];
	o[4] = pw * cw - px * cx - py * cy - pz * cz;
	o[5] = pw * cx + px * cw + py * cz - pz * cy;
	o[6] = pw * cy - px * cz + py * cw + pz * cx;
	o[7] = pw * cz + px * cy - py * cx + pz * cw;
}

static void hand_msg(unsigned char *o, int h, const struct q1handviz_link *l)
{
	memset(o, 0, HAND_MSG_LEN);
	o[0] = 0x03, o[1] = 0x17;
	put16(o + 4, HAND_MSG_LEN - 8);
	// The root as Valve's Android client sends it: always the identity, the hand's place in the wrist (its
	// ConvertJointsToSkeleton starts from a constant root and wrist; 2026-12-09: with driver_quest1's root, turned by
	// ~117 degrees and 14 cm out, the PC drew the hands ~30 cm away, the offset turning with the hand). So the root
	// goes into the bones under it: the wrist and the five aux bones (26-30).
	const float *r = l->bones[0];
	float bones[31][8];
	memcpy(bones, l->bones, sizeof(bones));
	static const float ident[8] = {0, 0, 0, 1, 1, 0, 0, 0};
	memcpy(bones[0], ident, sizeof(ident));
	for (int b = 1; b < 31; b = b == 1 ? 26 : b + 1)
		bone_under(bones[b], r, l->bones[b]);
	for (int b = 0; b < 31; b++)
		hand_bone(o + 8 + 8 * b, bones[b]);
	o[0x100] = (unsigned char)(h | 2); // bit 0 the hand (0 left), bit 1 tracked
	o[0x101] = (unsigned char)l->bits;
	put_floats(o + 0x103, l->tip, 7);
	put_floats(o + 0x11f, l->grip, 7);
}

// The PC's hand device takes the controller's static properties (VTE ids 0x0e left, 0x0f right: 0x488 bytes of
// device strings vrlink reads from SteamVR, then one byte), but only with that last byte 1: the same id with 0 is the
// controller's, and the PC keeps one value per id, so the controller device of that hand works again only once a 0 is
// sent back (driver_vrlink.dll 0x180a1b8e0). vrlink always sends 0, at the session's start and when a role changes
// (vrlink 0x29008). Its sender: each new value of an id gets the next 7-bit sequence number once the last one is
// acknowledged, chunks are sent again until acknowledged, and an acknowledgement it does not expect is ignored; the PC
// acknowledges every chunk and drops a value whose number is the one it completed last (vrlink 0x640b0, the PC's
// 0x180a8a910). So the shim sends its own values with numbers vrlink never uses toward the PC: its own numbers go out
// shifted by one more for each value of ours (and the PC's acknowledgements come back shifted back), and ours get the
// free number between. Only when vrlink has been quiet on that id for a second, so nothing of its is in flight.
#define VTE_PROPS_LEN 0x489
#define VTE_CHUNK 128
#define VTE_NCHUNK ((VTE_PROPS_LEN + VTE_CHUNK - 1) / VTE_CHUNK)
#define VTE_RESEND_NS 30000000ull

static struct vte_side {
	unsigned char item[VTE_PROPS_LEN], part[VTE_PROPS_LEN]; // vrlink's last whole value; the one coming
	bool have_item;
	int part_seq;      // vrlink's number of `part`, -1 none
	int item_seq;      // vrlink's number of `item`
	uint32_t part_got; // its chunks seen
	int vr_seq;        // vrlink's number of its last value, -1 none
	uint64_t vr_seen;  // when vrlink last sent a chunk of this id
	int off;           // added to vrlink's numbers toward the PC
	int pc_flag;       // what the PC holds: 0 vrlink's controller, 1 our hand
	int inj_flag;      // the value of ours in flight, -1 none
	int inj_seq;
	uint32_t inj_acked;
	uint64_t inj_sent;
	int inj_next;       // the chunk to send first next time (round robin over the unacknowledged ones)
	uint64_t inj_start, inj_logged;
	uint64_t active_at; // the hand was last the device then
} vte[2];
static pthread_mutex_t hands_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t hands_key; // the session the state above is of

static void vte_reset(void)
{
	memset(vte, 0, sizeof(vte));
	for (int h = 0; h < 2; h++)
		vte[h].part_seq = vte[h].vr_seq = vte[h].inj_flag = -1;
	hands_on[0] = hands_on[1] = false;
}

// Walks the VTE records of a 03 0d message's data (8-bit ids): f(rec, len, ctx) on each; false if malformed.
static size_t vte_rec_len(const unsigned char *r, size_t room)
{
	if (!(r[0] & 0x80))
		return room >= 4 ? 4 : 0; // an acknowledgement: b0 = sequence, id, u16 chunk
	if (room < 8)
		return 0;
	uint16_t idx = get16(r + 2);
	uint32_t total = get32(r + 4);
	if ((uint64_t)idx * VTE_CHUNK >= total)
		return 0;
	size_t n = total - (size_t)idx * VTE_CHUNK;
	n = 8 + (n < VTE_CHUNK ? n : VTE_CHUNK);
	return n <= room ? n : 0;
}

// vrlink's own chunks going out (with hands_lock): kept whole for our copies, numbered past ours.
static void vte_out_msg(unsigned char *m, size_t mlen, uint64_t now)
{
	for (size_t at = 0; at < mlen;) {
		unsigned char *r = m + at;
		size_t n = vte_rec_len(r, mlen - at);
		if (!n)
			return;
		at += n;
		if (!(r[0] & 0x80) || (r[1] != 0x0e && r[1] != 0x0f) || get32(r + 4) != VTE_PROPS_LEN)
			continue;
		struct vte_side *v = &vte[r[1] - 0x0e];
		int seq = r[0] & 0x7f;
		uint16_t idx = get16(r + 2);
		if (seq != v->part_seq)
			v->part_seq = seq, v->part_got = 0;
		memcpy(v->part + (size_t)idx * VTE_CHUNK, r + 8, n - 8);
		v->part_got |= 1u << idx;
		if (v->part_got == (1u << VTE_NCHUNK) - 1) {
			memcpy(v->item, v->part, VTE_PROPS_LEN);
			if (!v->have_item || seq != v->item_seq) { // a new value of vrlink's replaces ours on the PC
				v->pc_flag = v->item[VTE_PROPS_LEN - 1];
				hands_on[r[1] - 0x0e] = v->pc_flag == 1;
			}
			v->item_seq = seq;
			v->have_item = true;
		}
		v->vr_seq = seq;
		v->vr_seen = now;
		r[0] = (unsigned char)(0x80 | ((seq + v->off) & 0x7f));
	}
}

// The PC's acknowledgements coming in (with hands_lock): ours counted, vrlink's shifted back to its numbers.
static bool vte_in_msg(unsigned char *m, size_t mlen)
{
	bool changed = false;
	for (size_t at = 0; at < mlen;) {
		unsigned char *r = m + at;
		size_t n = vte_rec_len(r, mlen - at);
		if (!n)
			break;
		at += n;
		if ((r[0] & 0x80) || (r[1] != 0x0e && r[1] != 0x0f))
			continue;
		int h = r[1] - 0x0e;
		struct vte_side *v = &vte[h];
		int seq = r[0] & 0x7f;
		uint16_t idx = get16(r + 2);
		if (v->inj_flag >= 0 && seq == v->inj_seq && idx < VTE_NCHUNK) {
			if (!v->inj_acked)
				fprintf(stderr, "quest1_v4l2: vrlink: hands: the PC acknowledges the %s %s (%.0f ms)\n", h ? "right" : "left",
				        v->inj_flag ? "hand" : "controller", (vnum_ns() - v->inj_start) / 1e6);
			v->inj_acked |= 1u << idx;
			if (v->inj_acked == (1u << VTE_NCHUNK) - 1) {
				v->pc_flag = v->inj_flag;
				v->inj_flag = -1;
				hands_on[h] = v->pc_flag == 1;
				fprintf(stderr, "quest1_v4l2: vrlink: hands: the PC took the %s %s\n", h ? "right" : "left",
				        v->pc_flag ? "hand" : "controller back");
			}
		}
		if (v->off) {
			r[0] = (unsigned char)((seq - v->off) & 0x7f); // an acknowledgement of ours lands on a value vrlink is done with
			changed = true;
		}
	}
	return changed;
}

// Our value for hand h starts when the hand's state and the PC's differ (with hands_lock).
static void vte_decide(int h, uint64_t now)
{
	struct vte_side *v = &vte[h];
	int want = now - v->active_at < 1000000000ull && v->active_at ? 1 : 0;
	if (v->inj_flag >= 0 || want == v->pc_flag || !v->have_item || v->vr_seq < 0 || now - v->vr_seen < 1000000000ull)
		return;
	v->off++;
	v->inj_flag = want;
	v->inj_seq = (v->vr_seq + v->off) & 0x7f;
	v->inj_acked = 0;
	v->inj_sent = 0;
	v->inj_next = 0;
	v->inj_start = v->inj_logged = now;
	fprintf(stderr, "quest1_v4l2: vrlink: hands: the %s %s's properties to the PC (number %d)\n", h ? "right" : "left",
	        want ? "hand" : "controller", v->inj_seq);
	if (!want)
		hands_on[h] = false; // back to the controller's entry at once; the PC gets its properties next
}

// The hand devices' own identity, as Valve's Android client sends it for OpenXR's hand interaction profile (its
// assets/config/controller_config.json, staticProps of /interaction_profiles/ext/hand_interaction_ext; read
// 2026-12-09, docs/hand-tracking.md 21), at VTE_StaticProps_t's offsets (its PackVTEProps): 128-byte strings at
// +0x04 tracking system, +0x84 serial, +0x104 manufacturer, +0x184 model, +0x204 render model, +0x284 resource root,
// +0x304 input profile, the float at +0x384, +0x388 controller type, +0x408 device type; the byte at +0x488 is 1.
static void vte_hand_identity(unsigned char *item, int h)
{
	static const struct
	{
		unsigned off;
		const char *v[2];
	} f[] = {
	    {0x004, {"vrlink", "vrlink"}},
	    {0x084, {"VRLINKQ_Hand_Left", "VRLINKQ_Hand_Right"}},
	    {0x104, {"VRLink", "VRLink"}},
	    {0x184, {"VRLink Hand Tracker (Left Hand)", "VRLink Hand Tracker (Right Hand)"}},
	    {0x204, {"shuttlecock", "shuttlecock"}},
	    {0x284, {"vrlink", "vrlink"}},
	    {0x304,
	     {"{vrlink}/input/svl_hand_interaction_augmented_input_profile.json",
	      "{vrlink}/input/svl_hand_interaction_augmented_input_profile.json"}},
	    {0x388, {"svl_hand_interaction_augmented", "svl_hand_interaction_augmented"}},
	    {0x408, {"vrlink/VRLINKQ_HandTracker_Left", "vrlink/VRLINKQ_HandTracker_Right"}},
	};
	for (unsigned i = 0; i < sizeof(f) / sizeof(f[0]); i++) {
		memset(item + f[i].off, 0, 128);
		memcpy(item + f[i].off, f[i].v[h], strlen(f[i].v[h]));
	}
	memset(item + 0x384, 0, 4); // flLaserMouseHmdAngleDegrees 0
}

// Appends a 03 0d message with our unacknowledged chunks to datagram d (with hands_lock); returns the new length.
static size_t vte_add(unsigned char *d, size_t len, size_t cap, uint64_t now)
{
	for (int h = 0; h < 2; h++) {
		struct vte_side *v = &vte[h];
		if (v->inj_flag < 0 || now - v->inj_sent < VTE_RESEND_NS)
			continue;
		if (now - v->inj_logged > 3000000000ull) {
			v->inj_logged = now;
			fprintf(stderr, "quest1_v4l2: vrlink: hands: the %s %s's properties still sent, chunks acknowledged %03x\n",
			        h ? "right" : "left", v->inj_flag ? "hand" : "controller", v->inj_acked);
		}
		size_t room = (cap < HAND_DGRAM_MAX ? cap : HAND_DGRAM_MAX);
		if (len + 8 + 8 + VTE_CHUNK > room)
			continue;
		unsigned char *m = d + len, *p = m + 8;
		unsigned char item[VTE_PROPS_LEN];
		memcpy(item, v->item, sizeof(item));
		item[VTE_PROPS_LEN - 1] = (unsigned char)v->inj_flag;
		if (v->inj_flag == 1)
			vte_hand_identity(item, h);
		// round robin from where the last datagram stopped: a value longer than one datagram goes out whole even
		// before any acknowledgement (2026-12-09: from chunk 0 each time, chunks 6-9 never left)
		for (int i = 0, c = v->inj_next; i < VTE_NCHUNK; i++, c = (c + 1) % VTE_NCHUNK) {
			if (v->inj_acked & (1u << c))
				continue;
			size_t n = VTE_PROPS_LEN - (size_t)c * VTE_CHUNK;
			n = n < VTE_CHUNK ? n : VTE_CHUNK;
			if ((size_t)(p - d) + 8 + n > room || (size_t)(p - m) + 8 + n > 0x400 + 8)
				break;
			p[0] = (unsigned char)(0x80 | v->inj_seq);
			p[1] = (unsigned char)(0x0e + h);
			put16(p + 2, (uint16_t)c);
			put32(p + 4, VTE_PROPS_LEN);
			memcpy(p + 8, item + (size_t)c * VTE_CHUNK, n);
			p += 8 + n;
			v->inj_next = (c + 1) % VTE_NCHUNK;
		}
		if (p == m + 8)
			continue;
		memset(m, 0, 8);
		m[0] = 0x03, m[1] = 0x0d;
		put16(m + 4, (uint16_t)(p - m - 8));
		len = (size_t)(p - d);
		v->inj_sent = now;
	}
	return len;
}

#define VLB_AT 0x110 // the block of the PC's frame header that carries its VTE records

// The VTE records of the message at b + at (n bytes at the pointer returned), NULL if it has none: a 03 0d message, or
// the PC's video frame header, 05 02, whose data holds a block at +0x110 (2026-12-09, driver_vrlink.dll 0x180a05a20;
// captured: "04 0e 08 00", the acknowledgement of chunk 8 of our value numbered 4 for id 0x0e): version byte 3 at
// +0xc, then the numbers of its 32- and 8-byte entries and the length of the VTE records after them.
static unsigned char *hands_vte(unsigned char *b, size_t len, size_t at, size_t *n)
{
	size_t ml = get16(b + at + 4);
	unsigned char *d = b + at + 8;
	if (at + 8 + ml > len)
		return NULL;
	if (b[at] == 0x03 && b[at + 1] == 0x0d)
		return *n = ml, d;
	if (b[at] == 0x05 && b[at + 1] == 0x02 && ml >= VLB_AT + 0x10 && d[VLB_AT + 0xc] == 3) {
		size_t s = VLB_AT + 0x10 + 32 * (size_t)d[VLB_AT + 0xd] + 8 * (size_t)d[VLB_AT + 0xe];
		*n = d[VLB_AT + 0xf];
		return s + *n <= ml ? d + s : NULL;
	}
	return NULL;
}

// True when the records hold one for the hands' ids (0x0e, 0x0f).
static bool vte_any_hand(const unsigned char *m, size_t mlen)
{
	for (size_t at = 0; at < mlen;) {
		size_t n = vte_rec_len(m + at, mlen - at);
		if (!n)
			return false;
		if (m[at + 1] == 0x0e || m[at + 1] == 0x0f)
			return true;
		at += n;
	}
	return false;
}

// A datagram the PC sent (b, len: one of vrlink's session, checked): the acknowledgements of the hands' properties.
// It runs on vrlink's receiving threads (real time, one per link) for every datagram: they are only looked at here,
// without the lock or the check's words, unless a record of the hands' ids is in them (2026-12-09: locking and
// summing every datagram took the two threads to 40-46 % of a core each and the stream trembled).
static void hands_in(unsigned char *b, size_t len)
{
	bool any = false;
	size_t n;
	unsigned char *m;
	for (size_t at = 8; !any && at + 8 <= len; at += 8 + (size_t)get16(b + at + 4))
		if ((m = hands_vte(b, len, at, &n)))
			any = vte_any_hand(m, n);
	if (!any)
		return;
	pthread_mutex_lock(&hands_lock);
	uint32_t k = __atomic_load_n(&vnum_key_in, __ATOMIC_RELAXED);
	if (k == hands_key) {
		uint32_t x = dgram_xor(b, len);
		bool changed = false;
		for (size_t at = 8; at + 8 <= len; at += 8 + (size_t)get16(b + at + 4))
			if ((m = hands_vte(b, len, at, &n)))
				changed |= vte_in_msg(m, n);
		if (changed)
			dgram_recheck(b, len, x);
	}
	pthread_mutex_unlock(&hands_lock);
}

// In a datagram copy of len bytes holding a 03 01 message: the hands the PC took are marked as hands in it and the
// ones that are the device get their 03 17 message appended. Returns the new length.
static size_t hands_add_locked(unsigned char *d, size_t len, size_t cap, uint64_t now);

// vrlink sends each datagram on every link (USB and Wi-Fi, 2026-12-09: 2 copies of each, the PC keeps the first to
// arrive): the copies get the same additions, made once for the first one.
static unsigned char hc_in[2048], hc_out[2048];
static size_t hc_inlen, hc_outlen;

static size_t hands_add(unsigned char *d, size_t len, size_t cap)
{
	uint64_t now = vnum_ns();
	pthread_mutex_lock(&hands_lock);
	if (hc_inlen == len && !memcmp(hc_in, d, len) && hc_outlen <= cap) {
		memcpy(d, hc_out, hc_outlen);
		len = hc_outlen;
	} else {
		bool keep = len <= sizeof(hc_in);
		if (keep)
			memcpy(hc_in, d, len);
		size_t in = len;
		len = hands_add_locked(d, len, cap, now);
		hc_inlen = keep && len <= sizeof(hc_out) ? in : 0;
		if (hc_inlen)
			memcpy(hc_out, d, len), hc_outlen = len;
	}
	pthread_mutex_unlock(&hands_lock);
	return len;
}

static size_t hands_add_locked(unsigned char *d, size_t len, size_t cap, uint64_t now)
{
	uint32_t k = __atomic_load_n(&vnum_key_out, __ATOMIC_RELAXED);
	if (k != hands_key) { // a new session: vrlink sends its values again, numbered from the start
		hands_key = k;
		vte_reset();
	}
	for (size_t at = 8; at + 8 <= len; at += 8 + (size_t)get16(d + at + 4))
		if (d[at] == 0x03 && d[at + 1] == 0x0d)
			vte_out_msg(d + at + 8, get16(d + at + 4), now);
	struct q1handviz_link l[2];
	bool act[2];
	// The PC's devices follow the headset's mode (hands or controllers), not each hand sample: a hand out of sight for
	// a moment stays a hand on the PC, as with Valve's Android client (2026-12-09: following the samples, the PC
	// switched back to the controller 2 s after the right hand left the cameras' view).
	bool mode = hands_mode(now);
	for (int h = 0; h < 2; h++) {
		act[h] = hands_read(h, &l[h]);
		if (mode)
			vte[h].active_at = now;
		vte_decide(h, now);
	}
	len = vte_add(d, len, cap, now);
	bool on[2] = {hands_on[0], hands_on[1]};
	if (!on[0] && !on[1])
		return len;
	size_t at, track = 0;
	for (at = 8; at + 8 <= len; at += 8 + (size_t)get16(d + at + 4))
		if (d[at] == 0x03 && d[at + 1] == 0x01 && get16(d + at + 4) >= 0x168)
			track = at;
	if (!track)
		return len;
	for (int h = 0; h < 2; h++) {
		if (!on[h])
			continue;
		// kind: hand, as long as the PC holds the hand's properties (the hand lost for a moment: no 03 17, and the
		// pose is vrlink's, the controller driver_quest1 shows where it was)
		d[track + 0x40 + 0x1c * h] = 1;
		if (!act[h] || len + HAND_MSG_LEN > cap || len + HAND_MSG_LEN > HAND_DGRAM_MAX)
			continue;
		hand_msg(d + len, h, &l[h]);
		len += HAND_MSG_LEN;
	}
	return len;
}

// The end of the last decoding in a 04 0f message (+8, of the picture at +2, the PC's number here), said as the PC should hear
// it: the PC times the next pictures by it (quest1_decode_said.h). With vnum_lock held.
static void said_when(unsigned char *m, unsigned mlen)
{
	static struct q1_said s;
	static uint16_t last_pc;
	static int32_t last_said;
	if (mlen < 4)
		return;
	struct timespec t; // vrlink's clock (quest1_vrlink_tick.h)
	clock_gettime(CLOCK_MONOTONIC_RAW, &t);
	const uint32_t end = get32(m + 8);
	if (!q1_said_is_end(end, (uint32_t)(t.tv_sec * 1000000ull + (uint64_t)t.tv_nsec / 1000)))
		return;
	const uint16_t pc = get16(m + 2);
	const struct gframe *g = &gate_frames[pc % GATE_FRAMES];
	uint32_t said = end + Q1_SAID_LATER_US;
	if (g->have_t && g->pc == pc) {
		if (pc != last_pc) // a picture is in several messages
			last_said = q1_said_took(&s, (int32_t)(end - g->t)), last_pc = pc;
		said = g->t + (uint32_t)last_said;
	}
	put32(m + 8, said ? said : 1);
}

// When vrlink took its last picture (04 0f, +28): vrlink says when its frame began, before its wait (seen_at).
static int32_t start_waited; // how long its last frame waited, us (quest1_late_start.h)

static void taken_when(unsigned char *m, unsigned mlen)
{
	const int32_t us = __atomic_load_n(&start_waited, __ATOMIC_RELAXED);
	if (us && mlen >= 24 && get32(m + 28))
		put32(m + 28, get32(m + 28) + (uint32_t)us);
}

// A datagram vrlink sends: returns buf, or copy with its video numbers the PC's and the hands (*lenp: its length).
static const void *dgram_out(const void *buf, size_t *lenp, unsigned char *copy, size_t cap)
{
	static const unsigned req[] = {2}, ack[] = {2, 6, 16, 24};
	const unsigned char *b = buf;
	const size_t len = *lenp;
	if (len > cap || !dgram_ok(b, len, &vnum_key_out))
		return buf;
	// The frames that wait are looked at again with each datagram vrlink sends (its poses, many a second), not only
	// when a video datagram comes: after a cut the PC's sender throttles (300 ms at most, while more than 5 frames
	// wait for their acknowledgement, docs/streaming.md), and the gate only found a frame missing, and asked for a
	// keyframe, when the next frame came after the throttle. The PC's reset at that request ends its throttle (57 ms
	// after it in the PC's log, 2026-12-08): asked as soon as the gap is known, the keyframe comes ~300 ms sooner.
	pthread_mutex_lock(&vnum_lock);
	if (gate_ready && vnum_started) {
		uint64_t now = vnum_ns();
		gate_check_all(now);
		vnum_ask_again(now);
	}
	pthread_mutex_unlock(&vnum_lock);
	size_t at;
	for (at = 8; at + 8 <= len; at += 8 + (size_t)get16(b + at + 4)) {
		if (b[at] == 0x03 && b[at + 1] == 0x01 && get16(b + at + 4) >= 26) {
			// vrlink's reset counter (+32; it matched the PC's "wgpReset:N" at each of its resets in a capture)
			uint16_t n = get16(b + at + 32);
			pthread_mutex_lock(&vnum_lock);
			if (vnum_reset_seen && n != vnum_reset_count) {
				vnum_armed = true; // the next gap is the reset's
				vnum_armed_at = vnum_ns();
				if (vnum_resets++ < 50)
					fprintf(stderr, "quest1_v4l2: vrlink: reset request %u after video message %u\n", n,
					        vnum_newest);
			}
			vnum_reset_seen = true;
			vnum_reset_count = n;
			pthread_mutex_unlock(&vnum_lock);
		}
	}
	// every datagram is copied: the hands' messages go out with any of them (hands_add)
	memcpy(copy, b, len);
	pthread_mutex_lock(&vnum_lock);
	for (at = 8; at + 8 <= len; at += 8 + (size_t)get16(b + at + 4)) {
		unsigned char *m = copy + at;
		unsigned mlen = get16(m + 4);
		if (m[0] == 0x03 && m[1] == 0x01 && mlen >= 26) {
			if (vnum_bump_want)
				vnum_bump++, vnum_bump_want = false;
			put16(m + 32, (uint16_t)(get16(m + 32) + vnum_bump));
			continue;
		}
		if (m[0] != 0x04 || (m[1] != 0x05 && m[1] != 0x0f))
			continue;
		const unsigned *f = m[1] == 0x05 ? req : ack;
		unsigned nf = m[1] == 0x05 ? 1 : 4;
		for (unsigned i = 0; i < nf; i++)
			if (f[i] + 2 <= 8 + mlen)
				put16(m + f[i], vnum_to_pc(get16(m + f[i])));
		if (m[1] == 0x0f)
			said_when(m, mlen), taken_when(m, mlen);
		// While a keyframe is awaited vrlink decodes nothing, so it acknowledges nothing, and the frames the gate drops
		// stay in the PC's count of frames sent and not acknowledged (dTXQ, docs/streaming.md): above 5 its sender
		// throttles up to 300 ms and cuts its rate each time (x0.14 after 310 ms, floor x0.004), and the rate climbs
		// back only while that count stays under 4. 2026-12-13, worn in VRChat: one burst every ~500 ms and nothing
		// between, audio too, for a minute, the PC logging its last acknowledged frame -1 at each reset; the keyframe
		// asked for needed 10 s to come. So the frames the gate is done with (dropped or handed on) are acknowledged as
		// decoded and received whole, each newest one once, as vrlink acknowledges a frame once.
		if (m[1] == 0x0f && vnum_need_key && vnum_done_set && vnum_done_pc != vnum_acked_pc) {
			for (unsigned i = 0; i < 2; i++) // +2 the last decoded, +6 the last received whole
				if (ack[i] + 2 <= 8 + mlen) {
					uint16_t v = get16(m + ack[i]);
					if (!v || (int16_t)(vnum_done_pc - v) > 0)
						put16(m + ack[i], vnum_done_pc);
				}
			vnum_acked_pc = vnum_done_pc;
		}
	}
	pthread_mutex_unlock(&vnum_lock);
	size_t n = hands_add(copy, len, cap);
	if (n == len && !memcmp(copy, b, len))
		return buf;
	dgram_recheck(copy, n, dgram_xor(b, len));
	*lenp = n;
	return copy;
}

EXPORT ssize_t recvfrom(int fd, void *buf, size_t len, int flags, struct sockaddr *from, socklen_t *fl)
{
	static ssize_t (*real)(int, void *, size_t, int, struct sockaddr *, socklen_t *);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "recvfrom");
	if (!is_vrlink() || (flags & MSG_PEEK))
		return real(fd, buf, len, flags, from, fl);
	for (;;) {
		ssize_t n = hold_take(fd, buf, len, from, fl);
		if (n > 0)
			return n;
		static __thread uint64_t last; // when this thread's last datagram came
		n = recv_batched(real, &last, fd, buf, len, flags, from, fl);
		if (n <= 0 || (size_t)n > len || vnum_in(fd, buf, (size_t)n, from, from && fl ? *fl : 0) == VN_PASS)
			return n;
	}
}

EXPORT ssize_t recv(int fd, void *buf, size_t len, int flags)
{
	static ssize_t (*real)(int, void *, size_t, int);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "recv");
	if (!is_vrlink() || (flags & MSG_PEEK))
		return real(fd, buf, len, flags);
	for (;;) {
		ssize_t n = hold_take(fd, buf, len, NULL, NULL);
		if (n > 0)
			return n;
		n = real(fd, buf, len, flags);
		if (n <= 0 || (size_t)n > len || vnum_in(fd, buf, (size_t)n, NULL, 0) == VN_PASS)
			return n;
	}
}

// (quest1_dead_link.h)
static void dead_link(ssize_t r)
{
	static __thread unsigned refused;
	const int e = errno;
	const unsigned us = q1_dead_link_wait(&refused, r, e);
	if (us)
		usleep(us);
	errno = e;
}

EXPORT ssize_t sendto(int fd, const void *buf, size_t len, int flags, const struct sockaddr *to, socklen_t tl)
{
	static ssize_t (*real)(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "sendto");
	unsigned char copy[2048];
	size_t n = len;
	if (!is_vrlink())
		return real(fd, buf, len, flags, to, tl);
	const void *out = dgram_out(buf, &n, copy, sizeof(copy));
	ssize_t r = real(fd, out, n, flags, to, tl);
	dead_link(r);
	return r == (ssize_t)n ? (ssize_t)len : r; // vrlink sees its own datagram sent
}

EXPORT ssize_t send(int fd, const void *buf, size_t len, int flags)
{
	static ssize_t (*real)(int, const void *, size_t, int);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "send");
	unsigned char copy[2048];
	size_t n = len;
	if (!is_vrlink())
		return real(fd, buf, len, flags);
	const void *out = dgram_out(buf, &n, copy, sizeof(copy));
	ssize_t r = real(fd, out, n, flags);
	dead_link(r);
	return r == (ssize_t)n ? (ssize_t)len : r;
}

// The views shared with vrcompositor's layer (quest1_views.h), made as vrlink starts.
static struct q1_views *views_shm;
static pthread_once_t views_once = PTHREAD_ONCE_INIT;

static void views_open_once(void)
{
	int fd = open(Q1_VIEWS_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
	void *m = fd >= 0 && ftruncate(fd, sizeof(*views_shm)) == 0
	              ? mmap(NULL, sizeof(*views_shm), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
	if (fd >= 0)
		close(fd);
	views_shm = m == MAP_FAILED ? NULL : m;
	fprintf(stderr, "quest1_v4l2: vrlink: views for vrcompositor in %s: %s\n", Q1_VIEWS_PATH,
	        views_shm ? "ok" : strerror(errno));
}

static struct q1_views *views_open(void)
{
	pthread_once(&views_once, views_open_once);
	return views_shm;
}

// The PC's sending paced (2026-12-14). The PC's link layer (driver_vrlink of SteamVR 2.19.7) queues each datagram
// into a ring per link that a thread sends with a non-blocking sendto; when a burst of big frames (the game's frame
// rate jumping back up) fills Windows' send queue, sendto fails, and that link sends nothing more until the link
// manager's next tick, up to 500 ms later (docs/streaming.md, "The PC's link pauses"); its throttle (300 ms holds)
// follows. Worn in VRChat over Wi-Fi the same day, these pauses were all that was left of the freezes: 0.2-0.7 s, in
// runs. The PC has a pacer for this, a token bucket in its multi-link send (0x180a69c6a: it sleeps the sending thread
// while the bytes sent run ahead of the rate) set by the shared value "gLimitMBPS" (Mbit/s, 0: none), which both
// sides read; vrlink's own debug pane sets it from the headset ("Change bandwidth limit.", 0x53878) with the setter
// 0x619d0 on the session's value store. That pane's pointer to the store exists only while the pane does, so the store
// is taken from the setter itself: it locks the store's mutex (store + 0x180) at 0x61a10, which vrlink calls for its
// own values all along (pthread_mutex_lock below sees it by its return address). Set to a rate above the stream's (the
// PC's target bandwidth, 160 Mbit/s) and under what the Wi-Fi carries (431 Mbit/s for a frame, p50,
// docs/streaming.md), so that a burst is spread instead of failing. Only for the vrlink build these offsets come from:
// its code is checked first.
#define PACE_MBPS 350.0
static bool pace_checked, pace_ok;
static uintptr_t pace_base, pace_lock_ret; // vrlink's load address; the setter's return address from its lock
static void *pace_seen, *pace_store; // the store the setter locked last; the one paced

static struct q1_seg pace_seg[8]; // its readable segments
static int pace_nseg;

static int pace_phdr(struct dl_phdr_info *info, size_t size, void *data)
{
	(void)size, (void)data;
	pace_base = (uintptr_t)info->dlpi_addr; // the first object: the program itself
	for (int i = 0; i < info->dlpi_phnum && pace_nseg < 8; i++) {
		const ElfW(Phdr) *p = &info->dlpi_phdr[i];
		if (p->p_type == PT_LOAD && (p->p_flags & PF_R))
			pace_seg[pace_nseg++] = (struct q1_seg){p->p_vaddr, p->p_vaddr + p->p_memsz};
	}
	return 1;
}

static bool vrlink_has(uintptr_t off, const void *want, size_t n)
{
	return q1_code_is(pace_base, pace_seg, pace_nseg, off, want, n);
}

EXPORT int pthread_mutex_lock(pthread_mutex_t *m)
{
	static int (*real)(pthread_mutex_t *);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "pthread_mutex_lock");
	if (pace_lock_ret && (uintptr_t)__builtin_return_address(0) == pace_lock_ret)
		__atomic_store_n(&pace_seen, (void *)((char *)m - 0x180), __ATOMIC_RELAXED);
	return real(m);
}

// vrlink's retransmission timer reads the time 1 ms ahead, so that a packet the receive thread stores between the
// timer's two reads can't end the stream (quest1_vrlink_tick.h, issue #8). Both return addresses are set once vrlink's
// code is checked (tick_check), from its watcher thread; until then, and in every other program, nothing changes.
static uintptr_t tick_helper_ret, tick_timer_ret;
// The return address of its frame's call that says when it will be seen (seen_at): 0, another vrlink, left alone
static uintptr_t start_ret;

EXPORT int clock_gettime(clockid_t id, struct timespec *ts)
{
	static int (*real)(clockid_t, struct timespec *);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "clock_gettime");
	int r = real(id, ts);
	uintptr_t helper_ret = __atomic_load_n(&tick_helper_ret, __ATOMIC_ACQUIRE);
	if (helper_ret && r == 0 && id == CLOCK_MONOTONIC_RAW &&
	    (uintptr_t)__builtin_return_address(0) == helper_ret) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wframe-address"
		// the helper's frame record (it saves x29 and x30 and points x29 at them before its call): x29 at entry here
		const uintptr_t *helper_frame = __builtin_frame_address(1);
#pragma GCC diagnostic pop
		if (q1_tick_is_timer(helper_ret, helper_frame, helper_ret, tick_timer_ret)) {
			q1_tick_ahead(ts, Q1_TICK_AHEAD_NS);
			static bool said;
			if (!said) {
				said = true;
				fprintf(stderr, "quest1_v4l2: vrlink: its retransmission timer reads the time 1 ms ahead\n");
			}
		}
	}
	return r;
}

// vrlink 2.19.3 (SteamOS 0.5.9): its time helper (CLOCK_MONOTONIC_RAW in microseconds) and the timer's call of it
// with the test that follows (ldr w1, [x20, #36]; sub; cmp w1, #0xf9f; b.ls)
static void tick_check(uintptr_t base)
{
	static const uint32_t helper[] = {0xa9be7bfd, 0x52800080, 0x910003fd, 0x910043e1, 0x97ff7c40};
	static const uint32_t timer[] = {0x97ff932f, 0xb9402681, 0x4b010001, 0x713e7c3f, 0x54fffb69};
	bool ok = vrlink_has(0x3c850, helper, sizeof(helper)) && vrlink_has(0x57b94, timer, sizeof(timer));
	if (ok) {
		__atomic_store_n(&tick_timer_ret, base + 0x57b98, __ATOMIC_RELAXED);
		__atomic_store_n(&tick_helper_ret, base + 0x3c864, __ATOMIC_RELEASE);
	}
	fprintf(stderr, "quest1_v4l2: vrlink: the retransmission timer's clock: %s\n",
	        ok ? "vrlink's timer found" : "not this vrlink build, left alone");
	// its frame's call of slot 60: ldr x2, [x2]; ldr x2, [x2, #480]; blr x2 (seen_at)
	static const uint32_t frame[] = {0xf9400042, 0xf940f042, 0xd63f0040};
	ok = vrlink_has(0x38d44, frame, sizeof(frame));
	if (ok)
		__atomic_store_n(&start_ret, base + 0x38d50, __ATOMIC_RELEASE);
	fprintf(stderr, "quest1_v4l2: vrlink: its frame's start: %s\n", ok ? "found" : "not this vrlink build, left alone");
}

static void pace_set(void)
{
	if (!pace_checked) {
		pace_checked = true;
		dl_iterate_phdr(pace_phdr, NULL);
		// the setter's first instructions, its lock call, and the key the debug pane uses, as in vrlink 2.19.3
		// (SteamOS 0.5.9)
		static const uint32_t setter[] = {0xa9b77bfd, 0x910003fd, 0xa9025bf5, 0xf0000ff5};
		static const uint32_t lock[] = {0xaa1703e0, 0x97feeac4}; // mov x0, x23 (store + 0x180); bl pthread_mutex_lock
		pace_ok = vrlink_has(0x619d0, setter, sizeof(setter)) && vrlink_has(0x61a0c, lock, sizeof(lock)) &&
		          vrlink_has(0x1c5348, "gLimitMBPS", 11);
		if (pace_ok)
			__atomic_store_n(&pace_lock_ret, pace_base + 0x61a14, __ATOMIC_RELAXED);
		fprintf(stderr, "quest1_v4l2: vrlink: the PC's pacing: %s\n",
		        pace_ok ? "vrlink's setter found" : "not this vrlink build, left alone");
		tick_check(pace_base);
	}
	void *store = __atomic_load_n(&pace_seen, __ATOMIC_RELAXED);
	if (!pace_ok || !store || store == pace_store)
		return;
	// a libstdc++ std::string (pointer, length, local buffer)
	struct {
		char *p;
		size_t len;
		char buf[16];
	} key;
	memcpy(key.buf, "gLimitMBPS", 11);
	key.p = key.buf;
	key.len = 10;
	((void (*)(void *, void *, double))(pace_base + 0x619d0))(store, &key, PACE_MBPS);
	pace_store = store;
	fprintf(stderr, "quest1_v4l2: vrlink: the PC's sending paced at %.0f Mbit/s (gLimitMBPS)\n", PACE_MBPS);
}

static void *rt_watch(void *arg)
{
	(void)arg;
	for (;;) {
		struct q1_views *v = views_open();
		if (v) { // vrlink runs, also while it submits nothing (the headset's dashboard open: seconds)
			struct timespec ts;
			clock_gettime(CLOCK_MONOTONIC, &ts);
			__atomic_store_n(&v->alive_ns, (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec, __ATOMIC_RELAXED);
		}
		DIR *d = opendir("/proc/self/task");
		struct dirent *de;
		while (d && (de = readdir(d))) {
			pid_t tid = (pid_t)atoi(de->d_name);
			char path[64], comm[32] = "";
			snprintf(path, sizeof(path), "/proc/self/task/%d/comm", tid);
			FILE *f = tid > 0 ? fopen(path, "r") : NULL;
			if (!f)
				continue;
			if (fgets(comm, sizeof(comm), f))
				comm[strcspn(comm, "\n")] = 0;
			fclose(f);
			for (size_t i = 0; i < sizeof(rt_threads) / sizeof(rt_threads[0]); i++) {
				if (!rt_name_is(comm, rt_threads[i].name) || sched_getscheduler(tid) != SCHED_OTHER)
					continue;
				struct sched_param p = {.sched_priority = rt_threads[i].prio};
				if (syscall(SYS_sched_setscheduler, tid, SCHED_FIFO, &p) == 0)
					fprintf(stderr, "quest1_v4l2: vrlink: %s realtime (SCHED_FIFO %d)\n", comm, p.sched_priority);
				else
					fprintf(stderr, "quest1_v4l2: vrlink: %s realtime: %s\n", comm, strerror(errno));
			}
			rt_off_wifi_cpu(tid);
		}
		if (d)
			closedir(d);
		pace_set();
		sleep(1);
	}
	return NULL;
}

// vrlink crashed (SIGSEGV) on its way out after many sessions (8 of 8 on 2026-11-20, 1 of 3 on 11-21): a thread of
// vrclient.so still waited on an object (null by then) while the main thread ran the shared libraries' destructors
// (core dump: the main thread in libstdc++'s __do_global_dtors_aux, the other in vrclient.so, x0 = 0). vrlink has shut
// SteamVR's client down itself by then ("SVLRoot::Shutdown() complete"). So exit() ends the process with its status
// before the libraries' destructors (and vrlink's own static ones): the handler is registered once vrlink asks for
// SteamVR's interfaces, after main started (registered in this library's constructor it would run last, after
// ld.so's, which glibc registers when main starts).
static void vrlink_exit(int status, void *arg)
{
	(void)arg;
	fflush(NULL);
	_exit(status);
}

__attribute__((constructor)) static void rt_watch_start(void)
{
	pthread_t t;
	if (is_vrlink() && pthread_create(&t, NULL, rt_watch, NULL) == 0) {
		pthread_setname_np(t, "q1rtwatch");
		pthread_detach(t);
	}
}

// vrlink submits each frame as a texture set: the 16 frame buffers it shared with vrcompositor and the index of the
// one to show (IVRClientInternal_XXX slot 40, vrlink.bin 0x340fc). vrclient gives vrcompositor the set's first
// texture as the eye texture, with the index (SubmitTextureSetInfo); vrcompositor then copies texture[index] into
// texture[0] with a method that does nothing in its Vulkan device (vrcompositor 0x7c9e0 -> 0x2c00c8, a bare ret), and
// shows texture[0]. So the headset showed vrlink's buffer 0 only, as the decoder wrote over it every 9 frames: a few
// pictures a second, each late (2026-11-12; vrlink itself picked a new frame every 1/72 s). Here the frame to show
// goes first in the set, which is then submitted with index 0: the same 16 buffers, two of them swapped.
enum { SLOT_SUBMIT_SET = 40, SET_MAX = 16 };
typedef uint32_t (*submit_set_t)(void *self, int32_t index, uint32_t count, const uint64_t *handles, const void *eye_l,
                                 const void *eye_r, const void *bounds_l, const void *bounds_r, uint32_t flags,
                                 double seconds);
static submit_set_t real_submit_set;
static void *client_vtable_copy[2 + NSLOTS];

// After an eye's VRTextureWithPoseAndDepth_t (144 bytes): two floats, the inset's place in the atlas, the view count
enum { EYE_INSET = 152, EYE_VIEWS = 168, SUBMIT_TEXTURE_WITH_DEPTH = 0x10 };

//! A submit's views (its insets' places): false if it has none (no picture, or not vrlink's kind of submit).
static bool views_of(const void *const eye[2], const void *const bounds[2], uint32_t flags, struct q1_views *n)
{
	memset(n, 0, sizeof(*n));
	n->eyes = 2;
	for (int e = 0; e < 2; e++) {
		uint32_t views;
		if (!(flags & SUBMIT_TEXTURE_WITH_DEPTH) || !eye[e] || !bounds[e])
			return false;
		memcpy(&views, (const char *)eye[e] + EYE_VIEWS, sizeof(views));
		memcpy(n->wide[e], bounds[e], sizeof(n->wide[e]));
		memcpy(n->inset[e], (const char *)eye[e] + EYE_INSET, sizeof(n->inset[e]));
		const float *w = n->wide[e], *r = n->inset[e];
		if (views != 2 || !(r[0] >= w[0] && r[0] < r[2] && r[2] <= w[2] && r[1] >= w[1] && r[1] < r[3] && r[3] <= w[3]))
			n->eyes = 0;
	}
	return true;
}

//! The insets' places, for vrcompositor's layer (quest1_views.h): written when they change. (Each picture's own go
//! with its pose: publish_pose.)
static void publish_views(const struct q1_views *nv)
{
	const struct q1_views n = *nv;
	struct q1_views *v = views_open();
	if (!v || (v->eyes == n.eyes && !memcmp(v->wide, n.wide, sizeof(n.wide)) && !memcmp(v->inset, n.inset, sizeof(n.inset))))
		return;
	uint32_t seq = __atomic_load_n(&v->seq, __ATOMIC_RELAXED);
	__atomic_store_n(&v->seq, seq | 1, __ATOMIC_RELAXED);
	__atomic_thread_fence(__ATOMIC_RELEASE);
	v->eyes = n.eyes;
	memcpy(v->wide, n.wide, sizeof(n.wide));
	memcpy(v->inset, n.inset, sizeof(n.inset));
	__atomic_store_n(&v->seq, (seq | 1) + 1, __ATOMIC_RELEASE);
}

// After an eye's offset: its VRTextureWithPose_t's head pose (HmdMatrix34_t, row-major)
enum { EYE_POSE = 16 };

static struct q1_poses *poses_shm; // made by the first picture's publish_pose

//! Each picture's head pose, for vrcompositor's layer (quest1_views.h q1_poses, quest1_modifier_pose.c): published
//! before the submit reaches vrcompositor, with the time and the picture's views (vw: none if NULL).
static void publish_pose(const void *eye, int32_t frame, uint64_t now, const struct q1_views *vw)
{
	struct q1_poses *p = poses_shm;
	static struct q1_picture_views *pv;
	static bool tried;
	if (!p && !tried) {
		tried = true;
		int fd = open(Q1_POSES_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
		void *m = fd >= 0 && ftruncate(fd, sizeof(*p)) == 0
		              ? mmap(NULL, sizeof(*p), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
		if (fd >= 0)
			close(fd);
		poses_shm = p = m == MAP_FAILED ? NULL : m;
		fprintf(stderr, "quest1_v4l2: vrlink: each picture's pose for vrcompositor in %s: %s\n", Q1_POSES_PATH,
		        p ? "ok" : strerror(errno));
		fd = open(Q1_PICTURE_VIEWS_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
		m = fd >= 0 && ftruncate(fd, sizeof(*pv)) == 0
		        ? mmap(NULL, sizeof(*pv), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
		if (fd >= 0)
			close(fd);
		pv = m == MAP_FAILED ? NULL : m;
		fprintf(stderr, "quest1_v4l2: vrlink: and its views in %s: %s\n", Q1_PICTURE_VIEWS_PATH,
		        pv ? "ok" : strerror(errno));
	}
	if (!p || !eye)
		return;
	float m[12];
	memcpy(m, (const char *)eye + EYE_POSE, sizeof(m));
	uint32_t n = __atomic_load_n(&p->n, __ATOMIC_RELAXED) + 1;
	__typeof__(p->p[0]) *e = &p->p[(n - 1) % Q1_POSES];
	__atomic_store_n(&e->seq, 0, __ATOMIC_RELAXED);
	__atomic_thread_fence(__ATOMIC_RELEASE);
	e->t_ns = now;
	e->frame = frame;
	memcpy(e->pose, m, sizeof(e->pose));
	if (pv) { // the picture's views, under the same number (quest1_views.h q1_picture_views)
		__typeof__(pv->v[0]) *ev = &pv->v[(n - 1) % Q1_POSES];
		__atomic_store_n(&ev->seq, 0, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_RELEASE);
		ev->eyes = vw ? vw->eyes : 0;
		if (vw) {
			memcpy(ev->wide, vw->wide, sizeof(ev->wide));
			memcpy(ev->inset, vw->inset, sizeof(ev->inset));
		}
		__atomic_store_n(&ev->seq, n, __ATOMIC_RELEASE);
	}
	// which of vrlink's frame buffers is which dma-buf, for the layer's kcmp (quest1_views.h)
	__atomic_store_n(&p->pid, (uint32_t)getpid(), __ATOMIC_RELAXED);
	bool changed = false;
	for (unsigned i = 0; i < Q1_POSES; i++) {
		int32_t f = q1dec_client_fd(i);
		changed |= __atomic_exchange_n(&p->fd[i], f, __ATOMIC_RELAXED) != f;
	}
	if (changed) // new frame buffers (or the first ones): the layer learns its images' buffers again
		__atomic_add_fetch(&p->fd_gen, 1, __ATOMIC_RELEASE);
	__atomic_store_n(&e->seq, n, __ATOMIC_RELEASE);
	__atomic_store_n(&p->n, n, __ATOMIC_RELEASE);
	syscall(SYS_futex, &p->n, FUTEX_WAKE, 1, NULL, NULL, 0); // the layer's thread that takes the pictures (quest1_live.c)
}

// What the user sees as a black flash, logged (journal, "quest1_v4l2: vrlink:") with the time of day, so that a flash
// seen worn can be matched: no new picture from vrlink for more than 100 ms (vrcompositor shows the last one again,
// re-projected: a freeze, not black), an empty submit passed on (no picture for 200 ms: vrcompositor draws no stream),
// a black picture (the whole decoded atlas black: the PC sent black) and a green one (no chroma). A run of black or
// green pictures is one line, with its length. Nothing of it was seen on the table under load (2026-11-17: desktop
// mode, 500 MB taken, load 19). Worn the same day: runs of 19-69 black pictures as VRChat started (its own black).
static void flash_log(const char *fmt, ...)
{
	struct timespec rt;
	clock_gettime(CLOCK_REALTIME, &rt);
	struct tm tm;
	localtime_r(&rt.tv_sec, &tm);
	char msg[400];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	fprintf(stderr, "quest1_v4l2: vrlink: %02d:%02d:%02d.%03ld %s\n", tm.tm_hour, tm.tm_min, tm.tm_sec,
	        rt.tv_nsec / 1000000, msg);
}

//! Where a gap in the stream comes from (2026-12-03): what went into the headset's decoder and came out of it since
//! the last picture (`at`: the decoder's flow then), so that a flash tells a decoder that held its frames (packets in,
//! no frames out, a long decode time) from one that got nothing to decode (no packets: vrlink's receive) and from
//! frames decoded but not submitted (vrlink's own wait).
static void flow_text(char *s, size_t n, uint64_t now, const struct q1dec_flow *at)
{
	struct q1dec_flow f;
	q1dec_client_flow(&f);
	snprintf(s, n, "; decoder since the last picture: %u packets in, %u frames out, last packet %.0f ms ago, last frame "
	         "%.0f ms ago, decode %.0f ms (max %.0f)", f.packets - at->packets, f.frames - at->frames,
	         f.packet_ns ? (now - f.packet_ns) / 1e6 : -1.0, f.frame_ns ? (now - f.frame_ns) / 1e6 : -1.0,
	         f.decode_ns / 1e6, f.decode_max_ns / 1e6);
}

// --- the stall recorder (2026-12-06)
// Worn, the stream froze for 3-8 s at a time, the sound with it (2026-12-05, docs/streaming.md): vrlink lost a frame,
// reset, and lost the frames it waited for after each reset again, every second, until its decoder was made anew.
// What lost them could not be made again on the table (a real stream with SteamVR's empty scene recovers in 0.3-1.6 s
// from receive cuts made on purpose). So every vrlink keeps the last ~50 s of its decoder's events and of the Wi-Fi's
// receive side in a ring, and when no picture came for a second, writes them out once the picture is back (or after
// 20 s) to ~/.local/share/quest1/stalls/stall-<time>.txt, the 5 s before the stall included; the journal says where.
// Events: P packet into venus (size, NAL type, timestamp), K packet given back undecoded, B packet buffer back from
// venus, F frame out of venus (timestamp, flags), S picture submitted to vrcompositor (frame), E empty submit passed
// on, N every 50 ms: wlan0's received packets and drops, UDP datagrams and socket drops, ksoftirqd/7's (the Wi-Fi's
// receive work, device/holo-cpuset.sh) time running and waiting for a CPU, in us. At most one file every 10 s, the
// last 40 kept; vrlink's own log lines about its decoder and resets follow (rec_vrlink_log). Costs: a ring of
// 16384 x 32 bytes, a thread reading five counters 20 times a second.
#define REC_N 16384
#define REC_KEEP 40
struct rec
{
	uint64_t ns;
	uint32_t v[5];
	char t;
};
static struct rec rec_ring[REC_N];
static unsigned rec_head;
static uint64_t rec_last_pic_ns;

static uint64_t mono_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void rec_add(char t, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e)
{
	if (!is_vrlink())
		return;
	struct rec *r = &rec_ring[__atomic_fetch_add(&rec_head, 1, __ATOMIC_RELAXED) % REC_N];
	r->t = 0; // (a half-written entry is skipped by the writer)
	r->ns = mono_ns();
	r->v[0] = a, r->v[1] = b, r->v[2] = c, r->v[3] = d, r->v[4] = e;
	__atomic_store_n(&r->t, t, __ATOMIC_RELEASE);
}

void q1rec_packet(unsigned size, unsigned nal, unsigned ts) { rec_add('P', size, nal, ts, 0, 0); }
void q1rec_skipped(unsigned ts) { rec_add('K', ts, 0, 0, 0, 0); }
void q1rec_packet_back(unsigned index) { rec_add('B', index, 0, 0, 0, 0); }
void q1rec_frame(unsigned ts, unsigned flags) { rec_add('F', ts, flags, 0, 0, 0); }

static unsigned long long read_ull(const char *path)
{
	char b[32] = "";
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return 0;
	ssize_t n = read(fd, b, sizeof(b) - 1);
	close(fd);
	return n > 0 ? strtoull(b, NULL, 10) : 0;
}

// /proc/net/snmp's Udp: InDatagrams and RcvbufErrors
static void udp_counters(unsigned long long *in, unsigned long long *rcvbuf)
{
	char b[4096];
	*in = *rcvbuf = 0;
	int fd = open("/proc/net/snmp", O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	ssize_t n = read(fd, b, sizeof(b) - 1);
	close(fd);
	if (n <= 0)
		return;
	b[n] = 0;
	char *h = strstr(b, "\nUdp: "), *v = h ? strstr(h + 1, "\nUdp: ") : NULL;
	if (!v)
		return;
	unsigned long long x[8] = {0}; // InDatagrams NoPorts InErrors OutDatagrams RcvbufErrors ...
	sscanf(v + 6, "%llu %llu %llu %llu %llu", &x[0], &x[1], &x[2], &x[3], &x[4]);
	*in = x[0], *rcvbuf = x[4];
}

static int ksoftirqd_pid(void)
{
	DIR *d = opendir("/proc");
	struct dirent *de;
	int found = 0;
	while (d && !found && (de = readdir(d))) {
		char path[300], comm[32] = "";
		snprintf(path, sizeof(path), "/proc/%s/comm", de->d_name);
		int fd = de->d_name[0] >= '0' && de->d_name[0] <= '9' ? open(path, O_RDONLY | O_CLOEXEC) : -1;
		if (fd < 0)
			continue;
		ssize_t n = read(fd, comm, sizeof(comm) - 1);
		close(fd);
		if (n > 0 && !strncmp(comm, "ksoftirqd/7\n", 12))
			found = atoi(de->d_name);
	}
	if (d)
		closedir(d);
	return found;
}

// vrlink's own log lines about its decoder and its resets, from the stall's window: vrlink writes them to
// ~/.local/share/Steam/logs/vrlink.txt, a file that a restart of Steam or SteamVR can delete while vrlink still writes
// to it, so it is read through vrlink's open descriptor (this runs inside vrlink). 2026-12-06: in the stalls with a
// lagging game vrlink asks for a keyframe after 300 ms without a decoded frame and makes its decoder anew after 800 ms
// ("SVLCodecV4L2::CheckStuck"), again and again; which of its paths runs is what this shows. Only lines about the
// codec and the stream's resets are copied (the log also holds the connection's details).
static void rec_vrlink_log(FILE *f, time_t from_rt)
{
	DIR *d = opendir("/proc/self/fd");
	if (!d)
		return;
	int fd = -1;
	struct dirent *e;
	while ((e = readdir(d)) && fd < 0) {
		char l[300], target[512];
		snprintf(l, sizeof(l), "/proc/self/fd/%s", e->d_name);
		ssize_t n = readlink(l, target, sizeof(target) - 1);
		if (n <= 0)
			continue;
		target[n] = 0;
		// vrlink's descriptor is write-only: opened again through /proc for reading (works on a deleted file too)
		if (strstr(target, "/logs/vrlink.txt"))
			fd = open(l, O_RDONLY | O_CLOEXEC);
	}
	closedir(d);
	struct stat st;
	if (fd < 0)
		return;
	if (fstat(fd, &st) != 0) {
		close(fd);
		return;
	}
	const off_t want = 512 * 1024;
	off_t off = st.st_size > want ? st.st_size - want : 0;
	size_t len = (size_t)(st.st_size - off);
	char *buf = malloc(len + 1);
	ssize_t got = buf ? pread(fd, buf, len, off) : -1;
	close(fd);
	if (got <= 0) {
		free(buf);
		return;
	}
	buf[got] = 0;
	struct tm tm;
	localtime_r(&from_rt, &tm);
	char from[16];
	snprintf(from, sizeof(from), "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
	static const char *const keep[] = {"SVLCodec", "eset", "IFrame", "etransmit", "acktrack", "bort", "ropped"};
	fprintf(f, "# vrlink.txt from %s, lines about its decoder and resets\n", from);
	for (char *line = buf, *next; line && *line; line = next) {
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		// "Sun Dec 06 2026 03:28:16.398123 [Info] - ...": the time of day at 16
		if (strlen(line) < 28 || strncmp(line + 16, from, 8) < 0)
			continue;
		for (size_t k = 0; k < sizeof(keep) / sizeof(keep[0]); k++)
			if (strstr(line, keep[k])) {
				fprintf(f, "# %s\n", line + 16);
				break;
			}
	}
	free(buf);
}

static void rec_write(uint64_t from, uint64_t gap_start, uint64_t gap_end)
{
	const char *home = getenv("HOME");
	char dir[256], path[320], tmp[330];
	snprintf(dir, sizeof(dir), "%s/.local/share/quest1/stalls", home && *home ? home : "/home/steamos");
	char mk[300];
	snprintf(mk, sizeof(mk), "%s/.local", home && *home ? home : "/home/steamos");
	mkdir(mk, 0755);
	strncat(mk, "/share", sizeof(mk) - strlen(mk) - 1);
	mkdir(mk, 0755);
	strncat(mk, "/quest1", sizeof(mk) - strlen(mk) - 1);
	mkdir(mk, 0755);
	mkdir(dir, 0755);
	struct timespec rt;
	clock_gettime(CLOCK_REALTIME, &rt);
	uint64_t now = mono_ns();
	int64_t to_rt = (int64_t)((uint64_t)rt.tv_sec * 1000000000ull + (uint64_t)rt.tv_nsec) - (int64_t)now;
	time_t gs = (time_t)(((int64_t)gap_start + to_rt) / 1000000000ll);
	struct tm tm;
	localtime_r(&gs, &tm);
	snprintf(path, sizeof(path), "%s/stall-%04d%02d%02d-%02d%02d%02d.txt", dir, tm.tm_year + 1900, tm.tm_mon + 1,
	         tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
	snprintf(tmp, sizeof(tmp), "%s.part", path);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return;
	fprintf(f, "# no picture from %02d:%02d:%02d.%03u for %.0f ms (times: ms from that last picture)\n", tm.tm_hour,
	        tm.tm_min, tm.tm_sec, (unsigned)((((int64_t)gap_start + to_rt) / 1000000) % 1000), (gap_end - gap_start) / 1e6);
	fprintf(f, "# P size nal ts | K ts | B index | F ts flags | S frame | E | N wlan_rx wlan_drop udp_in udp_rcvbuf_err "
	           "ksoftirqd7_run_us ksoftirqd7_wait_us\n");
	unsigned head = __atomic_load_n(&rec_head, __ATOMIC_ACQUIRE);
	for (unsigned k = head > REC_N ? head - REC_N : 0; k < head; k++) {
		struct rec r = rec_ring[k % REC_N];
		char t = __atomic_load_n(&rec_ring[k % REC_N].t, __ATOMIC_ACQUIRE);
		if (!t || r.ns < from)
			continue;
		double ms = ((double)r.ns - (double)gap_start) / 1e6;
		switch (t) {
		case 'P': fprintf(f, "%9.1f P %u %u %u\n", ms, r.v[0], r.v[1], r.v[2]); break;
		case 'N': fprintf(f, "%9.1f N %u %u %u %u %u %u\n", ms, r.v[0], r.v[1], r.v[2], r.v[3], r.v[4] >> 16, r.v[4] & 0xffff); break;
		case 'F': fprintf(f, "%9.1f F %u 0x%x\n", ms, r.v[0], r.v[1]); break;
		case 'E': fprintf(f, "%9.1f E\n", ms); break;
		default: fprintf(f, "%9.1f %c %u\n", ms, t, r.v[0]); break;
		}
	}
	rec_vrlink_log(f, (time_t)(((int64_t)from + to_rt) / 1000000000ll));
	fclose(f);
	rename(tmp, path);
	flash_log("stall record: %s", path);
	// the last REC_KEEP kept (their names sort by time)
	struct dirent **list;
	int n = scandir(dir, &list, NULL, alphasort);
	int kept = 0;
	for (int i = n - 1; i >= 0; i--) {
		if (!strncmp(list[i]->d_name, "stall-", 6) && ++kept > REC_KEEP) {
			char old[600];
			snprintf(old, sizeof(old), "%s/%s", dir, list[i]->d_name);
			unlink(old);
		}
		free(list[i]);
	}
	if (n >= 0)
		free(list);
}

static void *rec_thread(void *arg)
{
	(void)arg;
	int ks = ksoftirqd_pid();
	char ks_path[64];
	snprintf(ks_path, sizeof(ks_path), "/proc/%d/schedstat", ks);
	unsigned long long rx0 = 0, dr0 = 0, in0 = 0, rb0 = 0, run0 = 0, wait0 = 0;
	uint64_t gap_start = 0, gap_end = 0, back_ns = 0, last_write = 0;
	bool in_gap = false, written = false;
	for (;;) {
		unsigned long long rx = read_ull("/sys/class/net/wlan0/statistics/rx_packets");
		unsigned long long dr = read_ull("/sys/class/net/wlan0/statistics/rx_dropped");
		unsigned long long in, rb, run = 0, wait = 0;
		udp_counters(&in, &rb);
		if (ks) {
			char b[96] = "";
			int fd = open(ks_path, O_RDONLY | O_CLOEXEC);
			ssize_t n = fd >= 0 ? read(fd, b, sizeof(b) - 1) : -1;
			if (fd >= 0)
				close(fd);
			if (n > 0)
				sscanf(b, "%llu %llu", &run, &wait);
		}
		if (rx0) {
			uint32_t ru = (uint32_t)((run - run0) / 1000), wu = (uint32_t)((wait - wait0) / 1000);
			rec_add('N', (uint32_t)(rx - rx0), (uint32_t)(dr - dr0), (uint32_t)(in - in0), (uint32_t)(rb - rb0),
			        (ru > 0xffff ? 0xffff : ru) << 16 | (wu > 0xffff ? 0xffff : wu));
		}
		rx0 = rx, dr0 = dr, in0 = in, rb0 = rb, run0 = run, wait0 = wait;
		uint64_t now = mono_ns(), last = __atomic_load_n(&rec_last_pic_ns, __ATOMIC_ACQUIRE);
		if (last && !in_gap && now - last > 1000000000ull) {
			in_gap = true, written = false;
			gap_start = last, back_ns = 0;
		}
		if (in_gap) {
			if (!back_ns && last > gap_start) // the first picture after the stall
				back_ns = now, gap_end = last;
			// 0.5 s after the picture came back, or a stall of 20 s
			if (!written && ((back_ns && now - back_ns > 500000000ull) || now - gap_start > 20000000000ull) &&
			    now - last_write > 10000000000ull) {
				rec_write(gap_start - 5000000000ull, gap_start, back_ns ? gap_end : now);
				last_write = now;
				written = true;
			}
			if (back_ns && now - back_ns > 500000000ull)
				in_gap = false;
		}
		usleep(50000);
	}
	return NULL;
}

__attribute__((constructor)) static void rec_start(void)
{
	pthread_t t;
	if (is_vrlink() && q1_log_enabled(Q1_LOG_CONF) && pthread_create(&t, NULL, rec_thread, NULL) == 0) {
		pthread_setname_np(t, "q1stallrec");
		pthread_detach(t);
	}
}

static void flash_watch(int32_t index, bool picture, bool passed_empty, uint64_t now)
{
	static uint64_t last_picture, gap_logged;
	static unsigned black_run, black_total, empty_run, gaps_unlogged, green_run;
	static struct q1dec_flow at; // the decoder's flow at the last picture
	char flow[240];
	if (passed_empty) {
		if (!empty_run++) {
			flow_text(flow, sizeof(flow), now, &at);
			if (last_picture)
				flash_log("empty submits passed on: no stream picture for %.0f ms%s", (now - last_picture) / 1e6, flow);
			else
				flash_log("empty submits passed on: no stream picture yet");
		}
		return;
	}
	if (!picture)
		return;
	if (empty_run) {
		flash_log("empty submits ended after %u", empty_run);
		empty_run = 0;
	}
	if (last_picture && now - last_picture > 100000000ull && now - last_picture < 10000000000ull) {
		// at most a line a second (a stream's start runs at ~10 pictures a second for a few seconds)
		if (now - gap_logged < 1000000000ull) {
			gaps_unlogged++;
		} else {
			flow_text(flow, sizeof(flow), now, &at);
			flash_log("no new picture for %.0f ms (%u more since the last such line)%s", (now - last_picture) / 1e6,
			          gaps_unlogged, flow);
			gap_logged = now;
			gaps_unlogged = 0;
		}
	}
	last_picture = now;
	q1dec_client_flow(&at);
	// black: every sample at most 24 (video black is 16; Aurora, a dark scene, has means of 29-53 and bright stars)
	unsigned m[4], peak, uv[2];
	bool sampled = index >= 0 && q1dec_client_frame_sample((unsigned)index, m, &peak, uv);
	bool black = sampled && peak <= 24;
	// green: what a picture with no chroma (U and V near 0 instead of 128 for grey) looks like, the mean chroma of the
	// whole atlas far below grey on both axes. (The green stream of 2026-11-17 was vrcompositor's simplified shader,
	// holo-frame-mode.sh; this tells a decoder or PC fault from the headset's drawing.)
	bool green = sampled && uv[0] < 80 && uv[1] < 80;
	if (green) {
		if (!green_run++)
			flash_log("green picture (no chroma): U %u V %u, luma %u %u %u %u", uv[0], uv[1], m[0], m[1], m[2], m[3]);
	} else if (green_run) {
		flash_log("green pictures ended after %u", green_run);
		green_run = 0;
	}
	if (black) {
		if (!black_run++)
			flash_log("black picture from the PC");
	} else if (black_run) {
		black_total += black_run;
		flash_log("black pictures ended after %u (%u since vrlink started)", black_run, black_total);
		black_run = 0;
	}
}

#define EMPTY_PASS_NS 3000000000ull // empty submits go to vrcompositor after this long without a picture (below)

// A picture shown again keeps the pose it was first shown with. vrlink takes each picture's pose from the frame's
// header, kept in its receive slot (16 of them, 0x58298); after its own reset it shows its last picture again while
// that slot already holds a frame 16 or more later, finds no header ("iRXFrameID N != pRXFrame->m_iFrameNumber M" in
// its log) and submits the picture with another pose for a few frames: the picture jumped for a frame (user, worn,
// 2026-12-08: "my menu in the middle of my view jumped to the top for one frame", 30 such lines in 3 minutes of cuts).
// A picture is a frame buffer and the count of decoded frames taken out of it (q1dec_client_frame_gen).
static void keep_picture_pose(int32_t frame, const void *eye_l, const void *eye_r)
{
	static struct
	{
		unsigned gen;
		bool set;
		unsigned char pose[2][48];
	} shown[SET_MAX];
	static unsigned kept;
	if (frame < 0 || frame >= SET_MAX || !eye_l || !eye_r)
		return;
	unsigned g = q1dec_client_frame_gen((unsigned)frame);
	unsigned char *p[2] = {(unsigned char *)eye_l + EYE_POSE, (unsigned char *)eye_r + EYE_POSE};
	if (!shown[frame].set || shown[frame].gen != g) {
		shown[frame].set = true;
		shown[frame].gen = g;
		memcpy(shown[frame].pose[0], p[0], 48);
		memcpy(shown[frame].pose[1], p[1], 48);
		return;
	}
	if (!memcmp(shown[frame].pose[0], p[0], 48) && !memcmp(shown[frame].pose[1], p[1], 48))
		return;
	memcpy(p[0], shown[frame].pose[0], 48); // vrlink's own submit structures, made again at each submit
	memcpy(p[1], shown[frame].pose[1], 48);
	if (kept++ < 50)
		fprintf(stderr, "quest1_v4l2: vrlink: frame buffer %d shown again with another pose: its own pose kept\n",
		        frame);
}

// An eye's VRTextureWithPoseAndDepth_t: the depth info's projection (HmdMatrix44_t, row-major) at byte 72, the one the
// PC rendered the picture with.
enum { EYE_PROJECTION = 72 };

//! The PC's projection of each eye as raw tangents (left right top bottom, OpenVR's GetProjectionRaw), logged when it
//! changes: to compare with the HMD's own (driver_quest1's "fov" line).
static void log_projection(const void *eye_l, const void *eye_r)
{
	static float logged[2][4];
	float t[2][4];
	bool changed = false;
	for (int e = 0; e < 2; e++) {
		float m[16];
		memcpy(m, (const char *)(e ? eye_r : eye_l) + EYE_PROJECTION, sizeof(m));
		if (!(m[0] > 0) || !(m[5] != 0))
			return;
		t[e][0] = (m[2] - 1) / m[0];
		t[e][1] = (m[2] + 1) / m[0];
		t[e][2] = (m[6] - 1) / m[5];
		t[e][3] = (m[6] + 1) / m[5];
		for (int i = 0; i < 4; i++)
			changed |= fabsf(t[e][i] - logged[e][i]) > 1e-4f;
	}
	if (!changed)
		return;
	memcpy(logged, t, sizeof(logged));
	fprintf(stderr,
	        "quest1_v4l2: vrlink: the PC's projection, tangents left %.4f %.4f %.4f %.4f, right %.4f %.4f %.4f %.4f\n",
	        t[0][0], t[0][1], t[0][2], t[0][3], t[1][0], t[1][1], t[1][2], t[1][3]);
}

// What the PC is told of the head (quest1_head_line.h, raw_pose below), and what its pictures say of it.
static struct q1_head_line head_line;
static pthread_mutex_t head_lock = PTHREAD_MUTEX_INITIALIZER;

static void head_line_seen(const void *eye_l, uint64_t now)
{
	float m[12];
	memcpy(m, (const char *)eye_l + EYE_POSE, sizeof(m));
	const double up[3] = {m[4], m[5], m[6]};
	double h;
	int64_t t;
	pthread_mutex_lock(&head_lock);
	q1_head_line_seen(&head_line, (int64_t)now, up, &h, &t);
	const double ahead = head_line.ahead * 1e3, half = head_line.half * 1e3;
	const unsigned seen = head_line.seen;
	pthread_mutex_unlock(&head_lock);
	static uint64_t told;
	static unsigned before;
	if (seen - before >= 100 && now - told > 60000000000ull) {
		told = now, before = seen;
		fprintf(stderr, "quest1_v4l2: vrlink: the PC draws %.0f ms ahead of the head's pose it takes, +-%.0f (%u pictures measured)\n",
		        ahead, half, seen);
	}
}

// --- vrlink at the panels' pace while the layer gives its pictures to Monado by themselves (quest1_own_pace.h)
#define SLOT_WAIT_POSES 2 // IVRCompositor_029
#ifndef PACE_SAY_NS
#define PACE_SAY_NS 60000000000ll
#endif
typedef int (*wait_poses_t)(void *self, void *render, uint32_t nrender, void *game, uint32_t ngame);
static wait_poses_t real_wait_poses;
static struct
{
	pthread_mutex_t lock;
	pthread_cond_t cond;
	enum q1_turn turn;
	void *self;
	int result; //!< vrcompositor's last answer
	bool runs;
	const struct q1d_vsync *page;
	int64_t last; //!< when vrlink's frame began
} pace = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER};

//! What became of vrlink's frames at the panels' pace, once a minute: those with a picture, those with none decoded in time, the ticks it had no frame for
static struct
{
	unsigned frames, pictures, missed;
	int64_t since;
} own_seen; // (vrlink's frame thread's)
static void pace_count(bool picture)
{
	own_seen.pictures += picture && pace.last;
}

//! Whether vrlink goes by itself now; the panels' vsync then.
static bool pace_own(int64_t *vsync, int64_t *period, int64_t *lead)
{
	const struct q1_poses *p = poses_shm;
	if (!p || !__atomic_load_n(&p->live, __ATOMIC_ACQUIRE))
		return false;
	if (!pace.page) {
		static uint64_t tried;
		const uint64_t now = vnum_ns();
		if (now - tried < 1000000000ull)
			return false;
		tried = now;
		const int fd = open(Q1D_VSYNC_FILE, O_RDONLY | O_CLOEXEC);
		struct stat st;
		void *m = fd >= 0 && fstat(fd, &st) == 0 && st.st_size >= (off_t)sizeof(*pace.page)
		              ? mmap(NULL, sizeof(*pace.page), PROT_READ, MAP_SHARED, fd, 0) : MAP_FAILED;
		if (fd >= 0)
			close(fd);
		if (m == MAP_FAILED)
			return false;
		pace.page = m;
	}
	for (int i = 0; i < 100; i++) {
		const uint32_t s = __atomic_load_n(&pace.page->seq, __ATOMIC_ACQUIRE);
		*vsync = __atomic_load_n(&pace.page->vsync_ns, __ATOMIC_RELAXED);
		*period = __atomic_load_n(&pace.page->period_ns, __ATOMIC_RELAXED);
		const uint32_t us = __atomic_load_n(&pace.page->lead_us, __ATOMIC_RELAXED);
		*lead = us ? us * 1000ll : Q1D_TICK_LEAD_NS;
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (!(s & 1) && s == __atomic_load_n(&pace.page->seq, __ATOMIC_RELAXED))
			return *vsync > 0 && q1d_period_ok(*period) && (int64_t)vnum_ns() - *vsync < 500000000; // (no vsync: the panels are off)
		if (i > 10)
			nanosleep(&(struct timespec){0, 10000}, NULL);
	}
	return false;
}

//! The thread that waits for vrcompositor's frames
static void *pace_thread(void *arg)
{
	(void)arg;
	pthread_setname_np(pthread_self(), "q1 real frames");
	const struct sched_param sp = {.sched_priority = 38}; // (vrlink's frame thread's; by the kernel's own call, glibc says it has it)
	syscall(SYS_sched_setscheduler, 0, SCHED_FIFO, &sp);
	pthread_mutex_lock(&pace.lock);
	for (;;) {
		while (pace.turn != Q1_TURN_WAIT)
			pthread_cond_wait(&pace.cond, &pace.lock);
		void *self = pace.self;
		pthread_mutex_unlock(&pace.lock);
		const int r = real_wait_poses(self, NULL, 0, NULL, 0);
		if (r)
			nanosleep(&(struct timespec){0, 5000000}, NULL); // (refused at once: not in a loop)
		pthread_mutex_lock(&pace.lock);
		pace.result = r;
		pace.turn = Q1_TURN_OPEN;
		pthread_cond_broadcast(&pace.cond);
	}
	return NULL;
}

//! vrlink's WaitGetPoses (its frame thread; it asks for no pose, it only waits)
static int wait_poses(void *self, void *render, uint32_t nrender, void *game, uint32_t ngame)
{
	int64_t vs, per, lead;
	const bool own = !nrender && !ngame && pace_own(&vs, &per, &lead);
	static int was = -1;
	if (was != own) {
		was = own;
		fprintf(stderr, "quest1_v4l2: vrlink: its frames go by %s\n", own ? "the panels' vsync" : "vrcompositor's");
		// its frame thread is now on time or its picture is a period late: right below Meta's tracking (48), above vrlink's other threads
		const struct sched_param sp = {.sched_priority = own ? 47 : 38};
		syscall(SYS_sched_setscheduler, 0, SCHED_FIFO, &sp);
	}
	pthread_mutex_lock(&pace.lock);
	pace.self = self;
	if (!own) {
		while (pace.turn == Q1_TURN_WAIT) // (it is asked already)
			pthread_cond_wait(&pace.cond, &pace.lock);
		const bool there = pace.turn == Q1_TURN_OPEN && pace.last;
		pace.last = 0;
		int r = pace.result;
		pthread_mutex_unlock(&pace.lock);
		if (!there)
			r = real_wait_poses(self, render, nrender, game, ngame);
		pthread_mutex_lock(&pace.lock);
		pace.result = r;
		pace.turn = Q1_TURN_OPEN;
		pthread_mutex_unlock(&pace.lock);
		return r;
	}
	if (!pace.runs) {
		pthread_t t;
		pace.runs = pthread_create(&t, NULL, pace_thread, NULL) == 0;
		if (pace.runs)
			pthread_detach(t);
	}
	if (pace.turn == Q1_TURN_NONE && pace.runs) {
		pace.turn = Q1_TURN_WAIT;
		pthread_cond_broadcast(&pace.cond);
	}
	const int r = pace.result;
	const int64_t before = pace.last, nowns = (int64_t)vnum_ns();
	const int64_t at = pace.last = q1_pace_next(nowns, before, vs, per, lead);
	own_seen.frames++;
	own_seen.missed += before && at - before > per * 3 / 2 ? (unsigned)((at - before + per / 2) / per - 1) : 0;
	if (nowns - own_seen.since > PACE_SAY_NS) {
		if (own_seen.since)
			fprintf(stderr, "quest1_v4l2: vrlink: its own frames in %.0f s: %u, %u with a picture; %u ticks without a frame\n", (nowns - own_seen.since) / 1e9,
			        own_seen.frames, own_seen.pictures, own_seen.missed);
		own_seen.since = nowns;
		own_seen.frames = own_seen.pictures = own_seen.missed = 0;
	}
	pthread_mutex_unlock(&pace.lock);
	const struct timespec t = {at / 1000000000, at % 1000000000};
	while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL) == EINTR) {
	}
	return r;
}

//! Whether this submit goes on to vrcompositor
static bool pace_submits(void)
{
	pthread_mutex_lock(&pace.lock);
	const bool r = !pace.last || pace.turn == Q1_TURN_OPEN;
	pthread_mutex_unlock(&pace.lock);
	return r;
}

//! ... and went
static void pace_submitted(void)
{
	pthread_mutex_lock(&pace.lock);
	if (pace.turn == Q1_TURN_OPEN)
		pace.turn = Q1_TURN_NONE;
	pthread_mutex_unlock(&pace.lock);
}

static void *compositor_vtable_copy[2 + NSLOTS];
static void patch_compositor(void *comp)
{
	void ***obj = comp;
	if (*obj == compositor_vtable_copy + 2)
		return;
	void **vt = *obj;
	void **copy = copy_vtable(comp, compositor_vtable_copy, SLOT_WAIT_POSES);
	if (!copy)
		return;
	real_wait_poses = (wait_poses_t)vt[SLOT_WAIT_POSES];
	copy[SLOT_WAIT_POSES] = (void *)wait_poses;
	*obj = copy;
}

static uint32_t submit_set(void *self, int32_t index, uint32_t count, const uint64_t *handles, const void *eye_l,
                           const void *eye_r, const void *bounds_l, const void *bounds_r, uint32_t flags,
                           double seconds)
{
	uint64_t set[SET_MAX];
	const int32_t frame = index; // the decoder's frame buffer
	q1dec_client_submits();
	if (handles && index > 0 && (uint32_t)index < count && count <= SET_MAX) {
		memcpy(set, handles, count * sizeof(set[0]));
		set[0] = handles[index];
		set[index] = handles[0];
		handles = set;
		index = 0;
	}
	struct q1_views vw;
	const bool have_views = views_of((const void *const[2]){eye_l, eye_r}, (const void *const[2]){bounds_l, bounds_r},
	                                 flags, &vw);
	if (have_views)
		publish_views(&vw);
	// The submit flags, logged when they change: vrcompositor reads its own bits from them (2026-12-02: bit 19, the
	// app's alpha blend, puts the room view under the scene; spatial encoding), so a stream drawn wrong shows here.
	static uint32_t logged_flags = ~0u;
	if (eye_l && eye_r && count && flags != logged_flags) {
		fprintf(stderr, "quest1_v4l2: vrlink: submit flags 0x%x\n", flags);
		logged_flags = flags;
	}
	if (eye_l && eye_r && count && (flags & SUBMIT_TEXTURE_WITH_DEPTH))
		log_projection(eye_l, eye_r);
	// An empty submit (no eyes, no textures) shows nothing: vrcompositor draws black for that frame. vrlink sends one
	// when it has no picture ready in time, which happens when the headset is loaded (a stream's start: a dozen in the
	// first 20 s, 2026-11-12), and the user saw the stream flash black. Between pictures it is left out, so that
	// vrcompositor shows the last picture again; a run of them (loading, the stream's end) still goes through.
	// 2026-12-03: after 200 ms they went through, and the headset's decoding often had gaps longer than that (the
	// journal's "empty submits passed on: no stream picture for 2xx ms", several a minute in some sessions): each was a
	// black flash of the whole stream (user, worn). They now go through only after EMPTY_PASS_NS without a picture: up to
	// then vrcompositor keeps the last picture, re-projected (it stays in place in the world).
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	uint64_t now = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
	static uint64_t last_picture;
	bool picture = eye_l && eye_r && count;
	if (picture) {
		last_picture = now;
		struct q1_views *v = views_open(); // the flags, for the room view under a keyed stream (quest1_views.h)
		if (v) {
			__atomic_store_n(&v->submit_flags, flags, __ATOMIC_RELAXED);
			__atomic_store_n(&v->submit_ns, now, __ATOMIC_RELEASE);
		}
	} else if (!eye_l && !eye_r && !count && last_picture && now - last_picture < EMPTY_PASS_NS) {
		return 0; // VRCompositorError_None
	}
	flash_watch(frame, picture, !picture && !eye_l && !eye_r && !count, now);
	if (picture) {
		rec_add('S', (uint32_t)frame, 0, 0, 0, 0);
		__atomic_store_n(&rec_last_pic_ns, now, __ATOMIC_RELEASE);
	} else if (!eye_l && !eye_r && !count) {
		rec_add('E', 0, 0, 0, 0, 0);
	}
	if (picture)
		keep_picture_pose(frame, eye_l, eye_r);
	if (picture) {
		head_line_seen(eye_l, now);
		publish_pose(eye_l, frame, now, have_views ? &vw : NULL);
	}
	pace_count(picture);
	if (!pace_submits())
		return 0; // (the layer has it; vrcompositor is still at its last frame)
	const uint32_t r = real_submit_set(self, index, count, handles, eye_l, eye_r, bounds_l, bounds_r, flags, seconds);
	pace_submitted();
	return r;
}

// vrlink's HMD pose (quest1_hmd_pose.h). vrlink reads SteamVR's raw driver pose of a device through
// IVRClientInternal_XXX slot 12 (vrclient copies it from vrserver's shared memory; vrlink.bin 0x56044, from its
// EventsThread), predicts it itself and sends it to the PC. The copy is a CLOCK_MONOTONIC time in ns then
// DriverPose_t (offsets checked against what driver_quest1 published, 2026-11-12). The time is vrserver's: when the
// pose came, plus a lead of its own (~39 ms from the driver's call on 2.17, ~1.005 s on 2.19.3), which is measured
// (raw_pose_lead) and kept, so that vrlink reads driver_quest1's pose of the head now as it would read a pose SteamVR
// had just been given.
enum {
	SLOT_RAW_POSE = 12,
	RAW_TIME = 0, RAW_TIME_OFFSET = 8, RAW_DFH_ROTATION = 0x48, RAW_DFH_TRANSLATION = 0x68, RAW_POSITION = 0x80,
	RAW_VELOCITY = 0x98, RAW_ROTATION = 0xc8, RAW_ANGULAR = 0xe8,
};
typedef uint64_t (*raw_pose_t)(void *self, uint32_t dev, void *out);
static raw_pose_t real_raw_pose;

static struct q1_hmd_pose *hmd_pose_open(uint64_t now)
{
	static struct q1_hmd_pose *p;
	static uint64_t tried;
	if (p || (tried && now - tried < 1000000000ull))
		return p;
	tried = now;
	int fd = open(Q1_HMD_POSE_PATH, O_RDWR | O_CLOEXEC);
	void *m = fd >= 0 ? mmap(NULL, sizeof(*p), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
	if (fd >= 0)
		close(fd);
	p = m == MAP_FAILED ? NULL : m;
	if (p)
		fprintf(stderr, "quest1_v4l2: vrlink: the head's pose from driver_quest1 (%s)\n", Q1_HMD_POSE_PATH);
	return p;
}

//! vrserver's lead on driver_quest1's poses (quest1_pose_lead.h: whatever its size, 35 ms to 1 s so far).
static bool raw_pose_lead(int64_t sample, int64_t *lead)
{
	static struct q1_pose_lead state;
	return q1_pose_lead(&state, sample, lead);
}

// A WMR controller's pose in the Touch's raw frame, as the PC draws it (quest1_vrlink_role.h,
// quest1_vrlink_grip_to_touch): its driver-from-head part, which vrlink applies as it does the Touch controllers'
// (controllers.cpp puts their raw frame there too).
static void wmr_as_touch(uint32_t dev, unsigned char *o)
{
	static signed char kind[64]; // 0 not known yet, 1 not a WMR controller, 2 a left one, 3 a right one
	if (dev >= sizeof(kind) || !real_system || !real_string)
		return;
	if (!kind[dev]) {
		char serial[128] = "";
		int err = 0;
		real_string(real_system, dev, 1002 /* SerialNumber */, serial, sizeof(serial), &err);
		if (err)
			return; // not there yet: asked again at its next pose
		kind[dev] = !quest1_vrlink_is_wmr(serial) ? 1 : strstr(serial, "Left") ? 2 : 3;
		if (kind[dev] > 1)
			fprintf(stderr, "quest1_v4l2: vrlink: device %u is a WMR controller: its pose goes in the Touch's frame\n", dev);
	}
	if (kind[dev] < 2)
		return;
	double q[4], t[3];
	memcpy(q, o + RAW_DFH_ROTATION, sizeof(q));
	memcpy(t, o + RAW_DFH_TRANSLATION, sizeof(t));
	const double qn = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
	if (!(qn > 0.99 && qn < 1.01))
		return; // not laid out as expected: left alone
	quest1_vrlink_grip_to_touch(kind[dev] == 2, q, t);
	memcpy(o + RAW_DFH_ROTATION, q, sizeof(q));
	memcpy(o + RAW_DFH_TRANSLATION, t, sizeof(t));
}

//! Once a minute in the log, when there were any: the calls that read no new pose of the driver's, by reason, and those that gave vrserver's own
static void raw_pose_count(uint64_t now, enum q1_hmd_read got, bool whole, bool have_lead, bool late)
{
	static unsigned calls, written, none, torn, no_lead, old;
	static uint64_t since;
	calls++, written += got == Q1_HMD_WRITTEN, none += got == Q1_HMD_NONE, torn += !whole, no_lead += !have_lead, old += late;
	if (!since)
		since = now;
	if (now - since < 60000000000ull)
		return;
	if (written + none + torn + no_lead + old)
		fprintf(stderr, "quest1_v4l2: vrlink: the head, of %u calls: the last pose again for %u caught half written, %u with none, %u with vrserver's half "
		                "written; vrserver's own for %u with its lead not known, %u with a pose too old\n", calls, written, none, torn, no_lead, old);
	calls = written = none = torn = no_lead = old = 0;
	since = now;
}

static uint64_t raw_pose(void *self, uint32_t dev, void *out)
{
	uint64_t r = real_raw_pose(self, dev, out);
	if (dev != 0 && out)
		wmr_as_touch(dev, out);
	if (dev != 0 || !out)
		return r;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	uint64_t now = (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
	pthread_mutex_lock(&head_lock);
	struct q1_hmd_pose *shm = hmd_pose_open(now);
	if (!shm) {
		pthread_mutex_unlock(&head_lock);
		return r;
	}
	__atomic_store_n(&shm->reader_ns, (int64_t)now, __ATOMIC_RELAXED);
	unsigned char *o = out;
	int64_t vr_time, lead = 0;
	memcpy(&vr_time, o + RAW_TIME, sizeof(vr_time));
	bool have_lead = raw_pose_lead(vr_time - __atomic_load_n(&shm->publish_ns, __ATOMIC_ACQUIRE), &lead);
	static struct q1_hmd_pose last;
	const enum q1_hmd_read got = q1_hmd_read(shm, &last);
	struct q1_hmd_pose p = last;
	double q[4];
	memcpy(q, o + RAW_ROTATION, sizeof(q));
	double qn = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
	// a copy laid out as expected: a unit quaternion where the rotation goes (once: vrserver may be writing this one)
	static bool laid_out;
	const bool whole = qn > 0.99 && qn < 1.01;
	laid_out |= whole;
	// the driver's pose, not too old
	const bool keeps = q1_head_line_keeps((int64_t)now, p.time_ns);
	raw_pose_count(now, got, whole, have_lead, p.valid && !keeps);
	if (have_lead && p.valid && keeps && laid_out) {
		int64_t t = p.time_ns + lead;
		double zero = 0;
		memcpy(o + RAW_TIME, &t, sizeof(t));
		memcpy(o + RAW_TIME_OFFSET, &zero, sizeof(zero));
		// Not the head as it is, but the line its next 80 ms go by, the same whichever pose the PC takes for a picture
		// (quest1_head_line.h). Before: its place and rates as measured, the angular one low-passed from 2026-11-13 to 17, then
		// braked as the head stops (2026-11-21), the eyes' speed about the neck (2026-12-24; docs/streaming.md has each).
		struct q1_head_pose is, line;
		memcpy(is.q, p.q, sizeof(is.q)), memcpy(is.p, p.pos, sizeof(is.p));
		memcpy(is.w, p.ang, sizeof(is.w)), memcpy(is.v, p.vel, sizeof(is.v));
		q1_head_line(&head_line, p.time_ns, &is, &line);
		memcpy(o + RAW_POSITION, line.p, sizeof(line.p));
		memcpy(o + RAW_ROTATION, line.q, sizeof(line.q));
		memcpy(o + RAW_ANGULAR, line.w, sizeof(line.w));
		memcpy(o + RAW_VELOCITY, line.v, sizeof(line.v));
	}
	pthread_mutex_unlock(&head_lock);
	return r;
}

// vrlink's frame (2.19.3, 0x38be0): WaitGetPoses returns, vrlink reads the time, asks IVRClientInternal_XXX slot 60 when its frame
// will be seen (0x38d4c), then takes the picture made for that moment and submits it at once. vrcompositor needs it much
// later: vrlink waits here, once it knows which vsync it draws for (waiting before, it draws for the next one), and takes a
// newer picture (quest1_late_start.h).
#define SLOT_SEEN_AT 60
typedef uint64_t (*seen_at_t)(void *self, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e);
static seen_at_t real_seen_at;

static uint64_t seen_at(void *self, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e)
{
	const uint64_t r = real_seen_at(self, a, b, c, d, e);
	const uintptr_t ret = __atomic_load_n(&start_ret, __ATOMIC_ACQUIRE);
	if (!ret || (uintptr_t)__builtin_return_address(0) != ret)
		return r;
	const int64_t began = pace.last; // (this thread's: 0, not at the panels' pace)
	if (began) {
		int64_t vs, vper, lead;
		if (a && pace_own(&vs, &vper, &lead)) {
			struct q1_seen s;
			memcpy(&s, (const void *)(uintptr_t)a, sizeof(s));
			if (q1_seen_own(&s, (int64_t)vnum_ns(), began + vper, vs, vper, lead))
				memcpy((void *)(uintptr_t)a, &s, sizeof(s));
		}
		static struct q1_keep k;
		static uint32_t made, at_keep_us = 5500;
		const struct q1_poses *pp = poses_shm;
		const uint32_t c = __atomic_load_n(&pp->copied, __ATOMIC_ACQUIRE);
		const int64_t per = __atomic_load_n(&pace.page->period_ns, __ATOMIC_RELAXED);
		if (c != made && q1d_period_ok(per)) {
			made = c;
			at_keep_us = (uint32_t)q1_keep_made(&k, __atomic_load_n(&pp->made_us, __ATOMIC_RELAXED), (int32_t)(per / 1000));
		}
		const int64_t now = (int64_t)vnum_ns(), go = began + per - at_keep_us * 1000ll;
		if (go > now && go - now < per) {
			const struct timespec t = {go / 1000000000, go % 1000000000};
			while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL) == EINTR) {
			}
		}
		const int64_t waited = (int64_t)vnum_ns() - now;
		__atomic_store_n(&start_waited, (int32_t)(waited / 1000), __ATOMIC_RELAXED);
		static int64_t told_ns;
		if (now - told_ns > 60000000000ll) {
			told_ns = now;
			fprintf(stderr, "quest1_v4l2: vrlink: takes its pictures %.1f ms before Monado's tick\n", at_keep_us / 1000.);
		}
		return r;
	}
	static struct q1_start s; // vrlink's frame thread only
	static uint32_t heard;
	const struct q1_poses *p = poses_shm;
	const uint32_t n = p ? __atomic_load_n(&p->copied, __ATOMIC_ACQUIRE) : 0;
	const uint64_t now = vnum_ns();
	static uint64_t heard_ns;
	if (n != heard) {
		heard = n, heard_ns = now;
		q1_start_copied(&s, __atomic_load_n(&p->copied_us, __ATOMIC_RELAXED));
	} else if (now - heard_ns > 1000000000ull && s.n) {
		memset(&s, 0, sizeof(s)); // no picture copied for a second: from the start
	}
	if (s.wait_us)
		nanosleep(&(struct timespec){0, s.wait_us * 1000l}, NULL);
	__atomic_store_n(&start_waited, s.wait_us, __ATOMIC_RELAXED);
	static uint64_t told;
	if (now - told > 60000000000ull) {
		told = now;
		fprintf(stderr, "quest1_v4l2: vrlink: takes its pictures %.1f ms later than it would\n", s.wait_us / 1000.);
	}
	return r;
}

// IVRClientInternal_XXX slot 51 (vrlink 2.19.3 0x29128 and 0x29144, just before it sends the two lists to the PC): one
// of the four lists of capabilities (quest1_vrlink_caps.h).
#define SLOT_CAPS 51
typedef uint64_t (*caps_t)(void *self, int list);
static caps_t real_caps;

static uint64_t client_caps(void *self, int list)
{
	uint64_t caps = real_caps(self, list), told = q1_caps_told(list, caps);
	static _Atomic int logged;
	if (list == Q1_CAPS_OWN && !logged++)
		fprintf(stderr, "quest1_v4l2: vrlink: SteamVR's capabilities %#llx, told to the PC as %#llx\n",
		        (unsigned long long)caps, (unsigned long long)told);
	return told;
}

static void patch_client(void *client)
{
	void ***obj = client;
	if (*obj == client_vtable_copy + 2)
		return;
	void **vt = *obj;
	void **copy = copy_vtable(client, client_vtable_copy, SLOT_SEEN_AT);
	if (!copy) {
		fprintf(stderr, "quest1_v4l2: vrlink: IVRClientInternal's vtable not found in the mappings: frames left alone\n");
		return;
	}
	real_submit_set = (submit_set_t)vt[SLOT_SUBMIT_SET];
	copy[SLOT_SUBMIT_SET] = (void *)submit_set;
	real_raw_pose = (raw_pose_t)vt[SLOT_RAW_POSE];
	copy[SLOT_RAW_POSE] = (void *)raw_pose;
	real_caps = (caps_t)vt[SLOT_CAPS];
	copy[SLOT_CAPS] = (void *)client_caps;
	real_seen_at = (seen_at_t)vt[SLOT_SEEN_AT];
	copy[SLOT_SEEN_AT] = (void *)seen_at;
	*obj = copy;
	fprintf(stderr, "quest1_v4l2: vrlink: each frame goes first in its texture set; the head's pose from driver_quest1\n");
}

static void patch_paths(void *paths)
{
	void ***obj = paths;
	if (*obj == paths_vtable_copy + 2)
		return;
	void **vt = *obj;
	void **copy = copy_vtable(paths, paths_vtable_copy, SLOT_PATH_HANDLE);
	if (!copy) {
		fprintf(stderr, "quest1_v4l2: vrlink: IVRPaths's vtable not found in the mappings: controls left alone\n");
		return;
	}
	real_path_handle = (path_handle_t)vt[SLOT_PATH_HANDLE];
	copy[SLOT_PATH_HANDLE] = (void *)input_path;
	*obj = copy;
	fprintf(stderr, "quest1_v4l2: vrlink: the Frame controller's controls read from the Touch's\n");
}

EXPORT void *VR_GetGenericInterface(const char *version, int *err)
{
	static void *(*real)(const char *, int *);
	if (!real)
		*(void **)&real = dlsym(RTLD_NEXT, "VR_GetGenericInterface");
	if (!real) {
		if (err)
			*err = 105; // VRInitError_Init_InterfaceNotFound
		return NULL;
	}
	void *p = real(version, err);
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	if (p && version && is_vrlink()) {
		pthread_mutex_lock(&lock);
		static bool exit_set;
		if (!exit_set)
			exit_set = on_exit(vrlink_exit, NULL) == 0;
		if (!strcmp(version, "IVRSystem_026"))
			patch(p);
		else if (!strcmp(version, "IVRClientInternal_XXX"))
			patch_client(p);
		else if (!strcmp(version, "IVRCompositor_029"))
			patch_compositor(p);
		else if (!strcmp(version, "IVRPaths_002"))
			patch_paths(p);
		pthread_mutex_unlock(&lock);
	}
	return p;
}
