// wmr_ledsweep: finds when a WMR controller's LEDs flash against the Quest's CONTROLLER exposures (docs/wmr-controllers.md,
// "Optical tracking"). It sends the controller's LED control packets itself (q1wmr_ledsync.h, the same packet and clock
// as q1wmrd), the flash time moved by a phase that sweeps a whole 33 ms period, and counts the bright pixels of the
// CONTROLLER frames at each phase: the LEDs show where the flash meets the 40 us exposure. Reads the controller's reports
// next to q1wmrd (hidraw gives each reader its own copy); q1wmrd must not time the LEDs meanwhile (the driver's
// led_pulse 0: no WMR controller in SteamVR, or SteamVR stopped). The panels must be on (no frames otherwise) and the
// controller in view of the cameras.
//
// Build on the headset: g++ -std=c++17 -O2 -I../../src/q1wmr -I../../src/steamvr-quest1 -o wmr_ledsweep wmr_ledsweep.cpp
// Run: wmr_ledsweep /dev/hidrawN [pulse 1..399] [step_us] [dwell_ms] [from_us] [to_us] [threshold]
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "q1wmr_ledsync.h"
#include "quest1_camera_ring.h"

static int64_t NowNs()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: %s /dev/hidrawN [pulse] [step_us] [dwell_ms] [from_us] [to_us] [threshold]\n", argv[0]);
		return 2;
	}
	const int pulse = argc > 2 ? atoi(argv[2]) : 399, step = argc > 3 ? atoi(argv[3]) : 500;
	const int dwell = argc > 4 ? atoi(argv[4]) : 500, from = argc > 5 ? atoi(argv[5]) : -16667;
	const int to = argc > 6 ? atoi(argv[6]) : 16667, thr = argc > 7 ? atoi(argv[7]) : 64;
	const int hid = open(argv[1], O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (hid < 0) {
		perror(argv[1]);
		return 1;
	}
	q1wmr::DeviceClock clock;
	q1wmr::Exposures exposures;
	const q1cam_ring_header *h = nullptr;
	const uint8_t *base = nullptr;
	uint32_t lastWc = 0;
	uint8_t cmd = 0, sync = 1;
	int64_t touched = 0, keepalive = 0, phaseStart = 0;
	int phase = from;
	long px = 0, frames = 0;
	const int64_t end = NowNs() + 600LL * 1000000000; // a hard limit: 10 minutes
	while (NowNs() < end) {
		const int64_t t = NowNs();
		if (t - touched > 1000000000) {
			int fd = open(Q1CAM_CTL_RING_PATH ".want", O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
			if (fd >= 0) {
				futimens(fd, nullptr);
				close(fd);
			}
			touched = t;
		}
		if (!h) {
			int fd = open(Q1CAM_CTL_RING_PATH, O_RDONLY | O_CLOEXEC);
			struct stat st;
			if (fd >= 0 && !fstat(fd, &st) && st.st_size > (off_t)sizeof(q1cam_ring_header)) {
				void *m = mmap(nullptr, st.st_size, PROT_READ, MAP_SHARED, fd, 0);
				if (m != MAP_FAILED)
					base = (const uint8_t *)m, h = (const q1cam_ring_header *)m, lastWc = h->write_count;
			}
			if (fd >= 0)
				close(fd);
		}
		pollfd p{hid, POLLIN, 0};
		poll(&p, 1, 2);
		uint8_t b[64];
		int n;
		while ((n = (int)read(hid, b, sizeof(b))) > 0)
			if (n == 45 && b[0] == 0x01)
				clock.Push(NowNs(), b[29] | b[30] << 8 | b[31] << 16 | (uint32_t)b[32] << 24);
		if (t - keepalive > 125000000) {
			const uint8_t k[2] = {0x05, cmd++};
			if (write(hid, k, 2) < 0)
				break;
			keepalive = t;
		}
		if (!h || h->write_count == lastWc)
			continue;
		const uint32_t wc = h->write_count;
		lastWc = wc;
		const uint32_t k = (wc - 1) % h->slot_count;
		const q1cam_ring_slot &s = h->slot[k];
		if (s.frame_type != Q1CAM_FRAME_CONTROLLER || !s.capture_mono_ns)
			continue;
		exposures.Add(s.capture_mono_ns);
		// this frame set's bright pixels; the first frames after a phase change still have the old phase (a fixed phase,
		// step 0, counts them all)
		if (phaseStart && (step == 0 || t - phaseStart > 150000000)) {
			for (unsigned c = 0; c < s.ncams && c < Q1CAM_MAX_CAMS; c++) {
				const uint8_t *img = base + h->header_size + (size_t)k * h->slot_bytes + s.cam[c].offset;
				for (int i = 0; i < 640 * 480; i++)
					px += img[i] >= thr;
			}
			frames++;
		}
		const int64_t next = exposures.Target(t, (int64_t)phase * 1000, 12000000); // the flash never in the past
		uint64_t us;
		if (next && clock.ToDeviceUs(next + (int64_t)phase * 1000, t, us)) {
			uint8_t pkt[12];
			q1wmr::LedControlPacket(pkt, cmd++, sync, pulse, us);
			sync = sync == 3 ? 1 : sync + 1;
			if (write(hid, pkt, sizeof(pkt)) < 0)
				break;
		}
		if (!phaseStart)
			phaseStart = t;
		if (t - phaseStart > (int64_t)dwell * 1000000) {
			printf("phase %+6d us: %7.1f bright pixels per frame set (%ld frame sets, period %.4f ms)\n", phase,
			       frames ? (double)px / frames : -1.0, frames, exposures.Period() / 1e6);
			fflush(stdout);
			px = frames = 0;
			phase += step;
			phaseStart = t;
			if (phase > to)
				break;
		}
	}
	return 0;
}
