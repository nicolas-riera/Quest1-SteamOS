// SPDX-License-Identifier: MIT
// wmrfake: WMR controllers as q1wmrd would publish them (src/q1wmr/q1wmr_shm.h), without any: connected, awake, held still.
// For what SteamVR does with them next to the Touch controllers (hand roles, wmr_mode.h) and what looking for their LEDs
// costs in the room as it is (the driver's "quest1: WMR tracking" line). Prints SteamVR's controllers and hand roles.
// Stop q1-wmr first (it would write the same slots); run as root for the shared memory, SteamVR's part as steamos:
//   g++ -O1 -I<openvr headers> wmrfake.cpp -o wmrfake -L/opt/steamvr/bin/linuxarm64 -lopenvr_api
//     -Wl,-rpath,/opt/steamvr/bin/linuxarm64
//   wmrfake hands SECS LEFT RIGHT [LEDS [SCRIPT]]
//     LEFT, RIGHT: 1 connected; LEDS: lines "M hand kind count ring x y z", then one "position normal" line an LED
//     (wmrrec's recordings give them; "-" for none). SCRIPT: lines "T HAND WHAT VALUE", applied T seconds after the start
//     and kept: WHAT is buttons (q1wmr_shm.h's bits, hex), trigger, squeeze, asleep, gyro (rad/s about x) or connected.
//     For the hands / controllers switch and the hotswap (wmr_mode.h) without anyone.
//   wmrfake roles
//   wmrfake setbool SECTION KEY 0|1      a SteamVR setting, e.g. driver_quest1 handAutoSwitch (put it back after)
#include "../../src/q1wmr/q1wmr_shm.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <openvr.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int64_t Now()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000ll + t.tv_nsec;
}

static int Roles()
{
	vr::EVRInitError e = vr::VRInitError_None;
	vr::IVRSystem *s = vr::VR_Init(&e, vr::VRApplication_Background);
	if (e != vr::VRInitError_None)
		return printf("VR_Init: %s\n", vr::VR_GetVRInitErrorAsEnglishDescription(e)), 1;
	for (uint32_t i = 0; i < vr::k_unMaxTrackedDeviceCount; i++) {
		if (s->GetTrackedDeviceClass(i) != vr::TrackedDeviceClass_Controller)
			continue;
		char model[64] = "";
		s->GetStringTrackedDeviceProperty(i, vr::Prop_ControllerType_String, model, sizeof(model));
		const int role = s->GetControllerRoleForTrackedDeviceIndex(i);
		printf("device %u %-24s connected %d, role %s, hint %d\n", i, model, s->IsTrackedDeviceConnected(i),
		       role == vr::TrackedControllerRole_LeftHand ? "left" : role == vr::TrackedControllerRole_RightHand ? "right" : "none",
		       s->GetInt32TrackedDeviceProperty(i, vr::Prop_ControllerRoleHint_Int32));
	}
	vr::VR_Shutdown();
	return 0;
}

static int SetBool(const char *section, const char *key, bool v)
{
	vr::EVRInitError e = vr::VRInitError_None;
	vr::VR_Init(&e, vr::VRApplication_Utility);
	if (e != vr::VRInitError_None)
		return printf("VR_Init: %s\n", vr::VR_GetVRInitErrorAsEnglishDescription(e)), 1;
	vr::EVRSettingsError se = vr::VRSettingsError_None;
	vr::VRSettings()->SetBool(section, key, v, &se);
	const bool now = vr::VRSettings()->GetBool(section, key, &se);
	printf("%s/%s = %d\n", section, key, now);
	vr::VR_Shutdown();
	return now == v ? 0 : 1;
}

int main(int argc, char **argv)
{
	if (argc > 1 && !strcmp(argv[1], "roles"))
		return Roles();
	if (argc > 4 && !strcmp(argv[1], "setbool"))
		return SetBool(argv[2], argv[3], atoi(argv[4]) != 0);
	if (argc < 5 || strcmp(argv[1], "hands"))
		return fprintf(stderr, "usage: wmrfake hands SECS LEFT RIGHT [LEDS] | roles\n"), 2;
	const int fd = open(Q1WMR_SHM_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0666);
	if (fd < 0 || fchmod(fd, 0666) || ftruncate(fd, sizeof(q1wmr_shm)))
		return perror(Q1WMR_SHM_PATH), 1;
	q1wmr_shm *m = (q1wmr_shm *)mmap(nullptr, sizeof(*m), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (m == MAP_FAILED)
		return perror("mmap"), 1;
	m->version = Q1WMR_SHM_VERSION, m->pid = (uint32_t)getpid();
	__atomic_store_n(&m->magic, Q1WMR_SHM_MAGIC, __ATOMIC_RELEASE);
	uint32_t kinds[2] = {Q1WMR_KIND_REFERENCE, Q1WMR_KIND_REFERENCE}; // the LEDS file's (an Odyssey's or a G2's: 2, 3)
	if (FILE *f = argc > 5 && strcmp(argv[5], "-") ? fopen(argv[5], "r") : nullptr) {
		int h, kind, n;
		float r[3];
		while (fscanf(f, " M %d %d %d %f %f %f", &h, &kind, &n, r, r + 1, r + 2) == 6 && h >= 0 && h < 2 && n <= Q1WMR_MAX_LEDS) {
			q1wmr_controller &c = m->hand[h];
			if (kind >= Q1WMR_KIND_REFERENCE && kind <= Q1WMR_KIND_G2)
				kinds[h] = (uint32_t)kind;
			memcpy(c.ring_pos, r, sizeof(r));
			for (int i = 0; i < n; i++) {
				float *p = c.led_pos[i], *q = c.led_normal[i];
				if (fscanf(f, "%f %f %f %f %f %f", p, p + 1, p + 2, q, q + 1, q + 2) != 6)
					return fprintf(stderr, "LEDS: cut short\n"), 1;
			}
			c.led_count = (uint32_t)n;
		}
		fclose(f);
	}
	bool on[2] = {atoi(argv[3]) != 0, atoi(argv[4]) != 0};
	struct Event
	{
		double t;
		int hand;
		char what[16];
		double value;
	};
	Event ev[256];
	int nev = 0, next = 0;
	if (FILE *f = argc > 6 ? fopen(argv[6], "r") : nullptr) {
		while (nev < 256 && fscanf(f, " %lf %d %15s %lf", &ev[nev].t, &ev[nev].hand, ev[nev].what, &ev[nev].value) == 4)
			if (ev[nev].hand >= 0 && ev[nev].hand < 2)
				nev++;
		fclose(f);
	}
	struct
	{
		uint32_t buttons = 0, asleep = 0;
		float trigger = 0, squeeze = 0, gyro = 0;
	} st[2];
	const int64_t start = Now(), end = start + (int64_t)(atof(argv[2]) * 1e9);
	uint32_t pulse[2] = {~0u, ~0u};
	while (Now() < end) {
		for (int h = 0; h < 2; h++) // the brightness the driver asks for (0: none)
			if (__atomic_load_n(&m->hand[h].led_pulse, __ATOMIC_ACQUIRE) != pulse[h]) {
				pulse[h] = __atomic_load_n(&m->hand[h].led_pulse, __ATOMIC_ACQUIRE);
				printf("%.1f s: %s LEDs at %u\n", (Now() - start) * 1e-9, h ? "right" : "left", pulse[h]);
				fflush(stdout);
			}
		for (; next < nev && Now() - start >= (int64_t)(ev[next].t * 1e9); next++) {
			const Event &e = ev[next];
			auto &x = st[e.hand];
			if (!strcmp(e.what, "buttons"))
				x.buttons = (uint32_t)e.value;
			else if (!strcmp(e.what, "trigger"))
				x.trigger = (float)e.value;
			else if (!strcmp(e.what, "squeeze"))
				x.squeeze = (float)e.value;
			else if (!strcmp(e.what, "asleep"))
				x.asleep = e.value != 0;
			else if (!strcmp(e.what, "gyro"))
				x.gyro = (float)e.value;
			else if (!strcmp(e.what, "connected"))
				on[e.hand] = e.value != 0;
			printf("%.1f s: %s %s %g\n", (Now() - start) * 1e-9, e.hand ? "right" : "left", e.what, e.value);
			fflush(stdout);
		}
		for (int h = 0; h < 2; h++) {
			q1wmr_controller &c = m->hand[h];
			__atomic_store_n(&c.seq, c.seq | 1, __ATOMIC_SEQ_CST);
			c.connected = on[h], c.kind = kinds[h], c.battery = 180, c.asleep = st[h].asleep;
			c.buttons = st[h].buttons, c.trigger = st[h].trigger, c.squeeze = st[h].squeeze;
			c.q[0] = 1, c.q[1] = c.q[2] = c.q[3] = 0;
			if (on[h]) {
				q1wmr_imu_sample &s = c.imu[c.imu_count % Q1WMR_IMU_RING];
				s = {};
				s.time_ns = c.time_ns = Now(), s.q[0] = 1, s.gyro[0] = st[h].gyro;
				c.imu_count++, c.samples++;
			}
			__atomic_store_n(&c.seq, c.seq + 1, __ATOMIC_SEQ_CST);
		}
		usleep(8700);
	}
	for (q1wmr_controller &c : m->hand) {
		__atomic_store_n(&c.seq, c.seq | 1, __ATOMIC_SEQ_CST);
		c.connected = 0;
		__atomic_store_n(&c.seq, c.seq + 1, __ATOMIC_SEQ_CST);
	}
	return 0;
}
