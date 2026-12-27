// q1wmrd: Windows Mixed Reality motion controllers (reference 0x065b, Samsung Odyssey 0x065d, HP G2 0x066a) on
// the Quest 1, over the headset's Bluetooth.
//
// BlueZ connects a paired controller as a HID device (hidraw over uhid). This daemon finds them in /sys/class/hidraw,
// reads each one's configuration (IMU calibration, LEDs; cached in /var/lib/q1wmr since it takes ~5 s over
// Bluetooth), turns its reports on and fuses its IMU into an orientation, and publishes buttons, axes and
// orientation per hand in /dev/shm/quest1-wmr (q1wmr_shm.h) for driver_quest1 (wmr.cpp). One thread per controller.
//
// It also marks the paired controllers Trusted in BlueZ: Steam's Bluetooth page pairs them without that, and the
// controller's own reconnection, when it is turned on, was then not accepted (2026-12-18: paired from Steam, the
// controller vibrated and lit up but the headset showed it not connected until it was trusted).
//
// PlayStation VR2 Sense controllers too (RunSense; src/q1sense, docs/controllers-psvr2.md): to the driver they are one more
// kind of the same.
//
// Protocol: q1wmr_proto.h (from Monado's WMR driver). Build: tools/build-native.sh. Unit: device/holo-wmr.sh.

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/hidraw.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../q1sense/q1sense_leds.h"
#include "../q1sense/q1sense_motion.h"
#include "../steamvr-quest1/quest1_camera_ring.h"
#include "q1wmr_config.h"
#include "q1wmr_ledsync.h"
#include "q1wmr_proto.h"
#include "q1wmr_shm.h"
#include "q1wmr_start.h"

using namespace q1wmr;

static const char *kCacheDir = "/var/lib/q1wmr";
static std::atomic<bool> g_stop{false};
static q1wmr_shm *g_shm = nullptr;
static std::mutex g_lock;              //!< g_busy, g_handOwner, g_retries
static std::set<std::string> g_busy;   //!< hidraw nodes a thread owns
static std::string g_handOwner[2];     //!< the node that owns each hand's slot
static Retries g_retries;              //!< controllers that did not start

static void Log(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static int64_t NowNs()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

// --- the shared memory -------------------------------------------------------------------------------------------

static bool OpenShm()
{
	// A new file, made beside the path and renamed over it: an older layout's size or mode does not carry over, and the
	// old file stays until the new one is complete, so it can't lend its inode to it (driver_quest1 notices the change
	// by the inode, q1wmr_shm_map.h).
	const std::string tmp = std::string(Q1WMR_SHM_PATH) + ".new";
	unlink(tmp.c_str());
	int fd = open(tmp.c_str(), O_RDWR | O_CREAT | O_EXCL, 0666);
	if (fd < 0 || ftruncate(fd, sizeof(q1wmr_shm)) != 0) {
		Log("q1wmrd: %s: %s", tmp.c_str(), strerror(errno));
		if (fd >= 0)
			close(fd);
		return false;
	}
	fchmod(fd, 0666); // driver_quest1 (vrserver, user steamos) writes the haptic requests
	void *m = mmap(nullptr, sizeof(q1wmr_shm), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (m == MAP_FAILED)
		return false;
	g_shm = (q1wmr_shm *)m;
	memset(g_shm, 0, sizeof(*g_shm));
	g_shm->version = Q1WMR_SHM_VERSION;
	g_shm->pid = (uint32_t)getpid();
	__atomic_store_n(&g_shm->magic, Q1WMR_SHM_MAGIC, __ATOMIC_RELEASE);
	if (rename(tmp.c_str(), Q1WMR_SHM_PATH) != 0) {
		Log("q1wmrd: %s: %s", Q1WMR_SHM_PATH, strerror(errno));
		return false;
	}
	return true;
}

//! Fill one hand's slot under its sequence counter.
template <class F> static void WriteSlot(int hand, F fill)
{
	q1wmr_controller *c = &g_shm->hand[hand];
	__atomic_store_n(&c->seq, c->seq + 1, __ATOMIC_RELEASE); // odd
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	fill(c);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	__atomic_store_n(&c->seq, c->seq + 1, __ATOMIC_RELEASE); // even
}

// --- the CONTROLLER exposures -----------------------------------------------------------------------------------------

//! The train starts this long before the exposure: its middle flash is centred on it. The controller flashes three
//! times, in the middle of three camera frames of 11.0964 ms (Windows' 90 Hz cameras: the firmware's ramp_controller.c,
//! Microsoft's Camera\PeriodNs), so 1.5 of those. The sweep of 2026-12-18 found the same three windows, and the middle
//! one the brightest, at -15.1 ms with the old clock, which was 1 to 2 ms late (q1wmr_ledsync.h, TimeSync).
static const int64_t kLedPhaseNs = -16644600;
//! Each flash is this wide: the exposure (0.4 ms at most) and what the clock and the frames' times can be off.
static const int kLedWidthUs = 3000;
//! and this wide while the clock is not known to kClockSureNs (the width costs battery, not light)
static const int kLedWidthUnsureUs = 5000;
static const int64_t kClockSureNs = 2500000;
//! The sample is this much later than its time in the report: with it both controllers, turned and shaken in front of the
//! cameras, are where their samples say (the worst 1 % 8 mm off, 17 to 19 without; worn recording, 2026-12-20).
static const int64_t kSampleLateNs = 4500000;
//! The Bluetooth chip asks a controller for its reports when it has something to send it, else every ~25 ms only: the
//! reports waited 11 ms (median), 20 ms (90 %), and the samples between were lost (gaps of 30-50 ms in motion, for a
//! 5 ms sample period). It ignores the QoS setup and flow specification. With a time sync every 5 ms: 2.5 and 6.5 ms
//! (2026-12-19). Only while the cameras run.
static const int64_t kPollNs = 5000000;
//! The same for a Sense, an output report at least this often: 265 samples a second instead of 147, 5.5 ms late (median) instead of 11
static const int64_t kSensePollNs = 8000000;
//! A Sense's settings are sent at least this long before the flash they are for (Exposures::Target)
static const int64_t kSenseLeadNs = 12000000;

//! camtap's ring of CONTROLLER frame sets (quest1_camera_ring.h), read for their capture times only: asked for without
//! the pixels (the .times file, touched every second).
class CtlRing
{
public:
	~CtlRing()
	{
		if (h)
			munmap((void *)h, len);
	}
	//! true when a new CONTROLLER frame set came since the last call (its capture time added to `exp`)
	bool Poll(q1wmr::Exposures &exp)
	{
		const int64_t t = NowNs();
		if (t - asked > 1000000000) {
			asked = t;
			int fd = open(Q1CAM_CTL_RING_PATH ".times", O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
			if (fd >= 0) {
				futimens(fd, nullptr);
				close(fd);
			}
		}
		if (!h && !Open())
			return false;
		const uint32_t wc = __atomic_load_n(&h->write_count, __ATOMIC_ACQUIRE);
		if (wc == last)
			return false;
		last = wc;
		const q1cam_ring_slot &s = h->slot[(wc - 1) % h->slot_count];
		const uint32_t seq = __atomic_load_n(&s.seq, __ATOMIC_ACQUIRE);
		const int64_t cap = s.capture_mono_ns;
		const bool controller = s.frame_type == Q1CAM_FRAME_CONTROLLER;
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if ((seq & 1) || !controller || !cap || __atomic_load_n(&s.seq, __ATOMIC_ACQUIRE) != seq)
			return false;
		exp.Add(cap);
		return true;
	}

private:
	bool Open()
	{
		const int64_t now = NowNs();
		if (now - tried < 1000000000)
			return false;
		tried = now;
		int fd = open(Q1CAM_CTL_RING_PATH, O_RDONLY | O_CLOEXEC);
		struct stat st;
		if (fd < 0)
			return false;
		if (fstat(fd, &st) == 0 && st.st_size >= (off_t)sizeof(q1cam_ring_header)) {
			void *m = mmap(nullptr, sizeof(q1cam_ring_header), PROT_READ, MAP_SHARED, fd, 0);
			if (m != MAP_FAILED) {
				h = (const q1cam_ring_header *)m, len = sizeof(q1cam_ring_header);
				if (h->magic != Q1CAM_RING_MAGIC || !h->slot_count) {
					munmap(m, len);
					h = nullptr;
				} else {
					last = h->write_count;
				}
			}
		}
		close(fd);
		return h != nullptr;
	}
	const q1cam_ring_header *h = nullptr;
	size_t len = 0;
	uint32_t last = 0;
	int64_t tried = 0, asked = 0;
};

// --- one controller ----------------------------------------------------------------------------------------------

struct Controller
{
	std::string node; //!< hidraw0...
	std::string connection; //!< its device in sysfs, another one each time it connects
	uint32_t kind;
	int hand; //!< 0 left, 1 right
	int fd = -1;
	uint8_t buf[256];

	int Read(int ms)
	{
		pollfd p{fd, POLLIN, 0};
		int r = poll(&p, 1, ms);
		if (r <= 0)
			return r < 0 && errno != EINTR ? -1 : 0;
		if (p.revents & (POLLERR | POLLHUP | POLLNVAL))
			return -1;
		int n = (int)read(fd, buf, sizeof(buf));
		return n < 0 ? (errno == EAGAIN || errno == EINTR ? 0 : -1) : n;
	}

	// (for Ask)
	bool Write(const uint8_t *d, size_t n) { return write(fd, d, n) == (ssize_t)n; }
	int64_t Now() const { return NowNs(); }
	bool Stop() const { return g_stop; }

	//! A firmware command and its answer; why there is none goes to the log.
	bool Command(uint8_t cmd, uint8_t block, uint32_t addr, uint8_t code, FwAnswer *a)
	{
		const Exchange x = Ask(*this, cmd, block, addr, code, a);
		if (x.result != Exchange::kAnswered && !g_stop)
			Log("q1wmrd: %s: command %u, block %u: %s", node.c_str(), cmd, block, x.Text().c_str());
		return x.result == Exchange::kAnswered;
	}

	//! A whole firmware block (only the known ones: 0, 2, 3; see q1wmr_proto.h).
	bool ReadBlock(uint8_t block, std::vector<uint8_t> &out)
	{
		FwAnswer a;
		if (!Command(kCmdRead, block, 0xffffffff, kCmdRead, &a))
			return false;
		const uint32_t size = a.remaining + a.len;
		if (size == 0 || size > (1u << 20))
			return false;
		out.assign(a.data, a.data + a.len);
		while (out.size() < size) {
			if (!Command(kCmdRead, block, size - (uint32_t)out.size(), kCmdRead, &a) || !a.len)
				return false; // (an empty answer: asked again for ever)
			size_t take = std::min<size_t>(a.len, size - out.size());
			out.insert(out.end(), a.data, a.data + take);
		}
		return true;
	}

	bool LoadConfig(Config &cfg)
	{
		// the cache file is named after a hash of the serial number (never logged)
		std::vector<uint8_t> info;
		if (!ReadBlock(3, info) || info.size() < 0x94) {
			Log("q1wmrd: %s: no serial block", node.c_str());
			return false;
		}
		uint64_t h = 1469598103934665603ull;
		for (int i = 0; i < 16; i++)
			h = (h ^ info[0x84 + i]) * 1099511628211ull;
		char path[96];
		snprintf(path, sizeof(path), "%s/controller-%016llx.json", kCacheDir, (unsigned long long)h);
		if (FILE *f = fopen(path, "rb")) {
			std::string s;
			char b[4096];
			size_t n;
			while ((n = fread(b, 1, sizeof(b), f)) > 0)
				s.append(b, n);
			fclose(f);
			if (ParseConfig(s.data(), s.size(), cfg))
				return true;
			Log("q1wmrd: %s: cached configuration unreadable, reading it again", node.c_str());
		}
		const int64_t t0 = NowNs();
		std::vector<uint8_t> blk;
		if (!ReadBlock(2, blk) || blk.size() < 3) {
			Log("q1wmrd: %s: configuration block not read", node.c_str());
			return false;
		}
		Deobfuscate(blk.data() + 2, blk.size() - 2);
		if (!ParseConfig((const char *)blk.data() + 2, blk.size() - 2, cfg)) {
			Log("q1wmrd: %s: configuration not understood", node.c_str());
			return false;
		}
		Log("q1wmrd: %s: configuration read in %.1f s (%zu LEDs)", node.c_str(), (NowNs() - t0) * 1e-9, cfg.leds.size());
		mkdir(kCacheDir, 0700);
		std::string tmp = std::string(path) + ".new";
		if (FILE *f = fopen(tmp.c_str(), "wb")) {
			size_t n = blk.size() - 2;
			while (n && blk[2 + n - 1] == 0)
				n--;
			bool ok = fwrite(blk.data() + 2, 1, n, f) == n;
			ok = fclose(f) == 0 && ok;
			if (ok)
				rename(tmp.c_str(), path);
			else
				unlink(tmp.c_str());
		}
		return true;
	}

	//! Both halves of a Sense's calibration; reading it also turns its full reports on
	bool SenseCalibration(q1sense::Calibration &cal)
	{
		uint8_t data[q1sense::kCalibrationLen];
		int halves = 0;
		for (int i = 0; i < 6 && halves != 3; i++) {
			uint8_t r[q1sense::kFeatureLen] = {q1sense::kCalibrationFeature};
			const int n = ioctl(fd, HIDIOCGFEATURE(sizeof(r)), r);
			halves |= n < 0 ? 0 : q1sense::AddCalibrationPart(r, (size_t)n, data);
		}
		return halves == 3 && q1sense::ParseCalibration(data, cal);
	}

	//! false: it did not start
	bool RunSense()
	{
		fd = open(("/dev/" + node).c_str(), O_RDWR | O_CLOEXEC);
		q1sense::Motion motion;
		if (fd < 0 || !SenseCalibration(motion.cal)) {
			Log("q1wmrd: %s: Sense controller: no calibration (%s)", node.c_str(), strerror(errno));
			if (fd >= 0)
				close(fd);
			return false;
		}
		Log("q1wmrd: %s: %s Sense controller running", node.c_str(), hand ? "right" : "left");
		WriteSlot(hand, [&](q1wmr_controller *c) {
			c->led_count = q1sense::kLeds;
			c->led_exposure_ns = 0;
			for (int i = 0; i < q1sense::kLeds; i++) {
				const q1sense::Led l = q1sense::LedOf(hand, i);
				for (int k = 0; k < 3; k++)
					c->led_pos[i][k] = (float)l.pos[k], c->led_normal[i][k] = (float)l.normal[k];
			}
			for (int k = 0; k < 3; k++)
				c->ring_pos[k] = (float)q1sense::kMiddle[hand][k];
		});
		q1wmr_controller *slot = &g_shm->hand[hand];
		q1sense::Vibration vibration(__atomic_load_n(&slot->haptic_seq, __ATOMIC_ACQUIRE));
		q1sense::Clock clock;
		q1sense::Output out;
		q1sense::Input in;
		q1wmr::Exposures exposures;
		CtlRing ring;
		int64_t lastSentFor = 0, lastSent = 0, statAt = NowNs();
		uint32_t samples = 0;
		std::vector<int64_t> late; // how long the samples took, since the last log line
		auto send = [&] {
			uint8_t r[q1sense::kOutputLen];
			out.host_us = (uint32_t)(NowNs() / 1000);
			q1sense::OutputReport(r, out);
			lastSent = NowNs();
			out.sequence = (out.sequence + 1) & 15, out.counter++;
			return write(fd, r, sizeof(r)) == (ssize_t)sizeof(r);
		};
		while (!g_stop) {
			bool due = false;
			const int level = vibration.Step(__atomic_load_n(&slot->haptic_seq, __ATOMIC_ACQUIRE), slot->haptic_amplitude,
			                                 slot->haptic_seconds, NowNs());
			out.rumble = level >= 0;
			if (level >= 0)
				out.amplitude = (uint8_t)level, due = true;
			// It flashes every cycle by itself; told again at each frame set, since the driver moves the phase at each
			// (wmr_leds.h, Phase). Its light has no brightness, only a length: led_pulse says whether to flash.
			const bool flash = __atomic_load_n(&slot->led_pulse, __ATOMIC_ACQUIRE);
			if (flash && ring.Poll(exposures) && clock.Known()) {
				const int16_t asked = __atomic_load_n(&g_shm->led_phase_us[hand], __ATOMIC_ACQUIRE);
				const int offsetUs = asked < 0 && asked > -30000 ? asked : q1sense::kHomeUs;
				const int64_t next = exposures.Target(NowNs(), (int64_t)(offsetUs - q1sense::kHomeUs) * 1000, kSenseLeadNs);
				if (next && next != lastSentFor) {
					out.leds = q1sense::FlashOn(clock, next, offsetUs, exposures.Period(), (uint8_t)(out.leds.sequence + 1));
					lastSentFor = next, due = true;
					const uint32_t k = __atomic_load_n(&slot->led_sent_count, __ATOMIC_RELAXED);
					slot->led_sent[k % Q1WMR_LED_RING] = q1wmr_led_sent{next, offsetUs, 100};
					__atomic_store_n(&slot->led_sent_count, k + 1, __ATOMIC_RELEASE);
					__atomic_store_n(&slot->led_exposure_ns, next, __ATOMIC_RELEASE);
				}
			} else if (!flash && out.leds.phase == q1sense::kLedPrescan) {
				out.leds.phase = q1sense::kLedOff, out.leds.sequence++, due = true; // (it wants the cycle for this too)
			}
			if (flash && NowNs() - lastSent > kSensePollNs)
				due = true;
			if (due && !send())
				break;
			const int n = Read(flash || vibration.On() ? 5 : 100);
			if (n < 0)
				break;
			if (n == 0 || !q1sense::ParseInput(buf, (size_t)n, hand, in))
				continue;
			clock.Report(in.device_ticks, NowNs());
			const bool fresh = motion.Update(in);
			if (fresh)
				late.push_back(NowNs() - clock.ToHost(in.imu_ticks));
			if (NowNs() - statAt > 30000000000ll) {
				std::sort(late.begin(), late.end());
				if (flash && !late.empty())
					Log("q1wmrd: %s Sense: %.0f samples/s, late by %.1f ms (median), %.1f (90 %%), %.1f (99 %%)", hand ? "right" : "left",
					    late.size() / 30.0, late[late.size() / 2] * 1e-6, late[late.size() * 9 / 10] * 1e-6,
					    late[late.size() * 99 / 100] * 1e-6);
				late.clear(), statAt = NowNs();
			}
			const q1wmr::Fusion &fusion = motion.fusion;
			double w[3], la[3];
			fusion.ToWorld(motion.gyro, w), fusion.ToWorld(motion.acc, la);
			la[1] -= 9.80665;
			float stick[2];
			q1sense::Stick(in.stick, stick);
			samples += fresh;
			WriteSlot(hand, [&](q1wmr_controller *c) {
				c->connected = fusion.started;
				c->kind = kind;
				c->asleep = 0;
				c->buttons = q1sense::SlotButtons(in);
				c->time_ns = clock.ToHost(in.imu_ticks) - q1sense::kSampleAgeNs;
				for (int i = 0; i < 4; i++)
					c->q[i] = (float)fusion.q[i];
				for (int i = 0; i < 3; i++)
					c->ang_vel[i] = (float)w[i];
				if (fresh && fusion.started) {
					q1wmr_imu_sample &m = c->imu[c->imu_count % Q1WMR_IMU_RING];
					m.time_ns = c->time_ns;
					memcpy(m.q, c->q, sizeof(m.q));
					for (int i = 0; i < 3; i++)
						m.lin_acc[i] = (float)la[i], m.gyro[i] = (float)motion.gyro[i];
					c->imu_count++;
				}
				c->trigger = in.trigger;
				c->squeeze = in.squeeze_proximity;
				c->stick[0] = stick[0], c->stick[1] = stick[1];
				c->pad[0] = in.trigger_proximity, c->pad[1] = 0;
				c->battery = in.battery > 0 ? (uint32_t)(in.battery * 255) : 0;
				c->samples = samples;
			});
		}
		if (out.leds.phase == q1sense::kLedPrescan) { // else it goes on flashing
			out.leds.phase = q1sense::kLedOff, out.leds.sequence++, out.rumble = true, out.amplitude = 0;
			send();
		}
		Log("q1wmrd: %s: %s Sense controller gone", node.c_str(), hand ? "right" : "left");
		close(fd);
		return true;
	}

	//! false: it did not start
	bool Run()
	{
		std::string dev = "/dev/" + node;
		fd = open(dev.c_str(), O_RDWR | O_CLOEXEC);
		if (fd < 0) {
			Log("q1wmrd: %s: %s", dev.c_str(), strerror(errno));
			return false;
		}
		Config cfg;
		auto failed = [&](const char *what, const Exchange &x) {
			if (!g_stop)
				Log("q1wmrd: %s: %s: %s", node.c_str(), what, x.Text().c_str());
		};
		if (!ResetController(*this, failed) || !LoadConfig(cfg)) {
			close(fd);
			return false;
		}
		// the status reports, then the IMU in them (Monado's wmr_controller_status_enable_cmd, imu_on_cmd)
		uint8_t on1[64] = {0x06, 0x03, 0x01, 0x00, 0x02}, on2[64] = {0x06, 0x03, 0x02, 0xe1, 0x02};
		if (write(fd, on1, 64) != 64 || write(fd, on2, 64) != 64) {
			Log("q1wmrd: %s: its reports could not be turned on: %s", node.c_str(), strerror(errno));
			close(fd);
			return false;
		}
		Log("q1wmrd: %s: %s controller (kind %u) running, %zu LEDs", node.c_str(), hand ? "right" : "left", kind,
		    cfg.leds.size());
		// the LEDs for the tracking (src/steamvr-quest1/wmr_track.h): WMR axes (x right, y down, z forward) to OpenXR's,
		// around the IMU
		double imu[3];
		SensorPosition(cfg.imu.acc, imu);
		WriteSlot(hand, [&](q1wmr_controller *c) {
			c->led_count = (uint32_t)std::min<size_t>(cfg.leds.size(), Q1WMR_MAX_LEDS);
			for (uint32_t i = 0; i < c->led_count; i++)
				for (int k = 0; k < 3; k++) {
					const double f = k ? -1 : 1;
					c->led_pos[i][k] = (float)(f * (cfg.leds[i].pos[k] - imu[k]));
					c->led_normal[i][k] = (float)(f * cfg.leds[i].normal[k]);
				}
			for (int k = 0; k < 3; k++)
				c->ring_pos[k] = (float)((k ? -1 : 1) * -imu[k]);
			c->led_exposure_ns = 0;
		});
		Fusion fusion;
		Input in;
		uint32_t lastTicks = 0, samples = 0;
		int64_t lastNs = 0;
		q1wmr_controller *slot = &g_shm->hand[hand];
		uint32_t hapticSeq = __atomic_load_n(&slot->haptic_seq, __ATOMIC_ACQUIRE);
		int64_t hapticEnd = 0; // when the running vibration stops (0: none)
		// the LEDs on the CONTROLLER exposures, while the driver asks (led_pulse)
		q1wmr::TimeSync clock;
		q1wmr::SendWindow window; // the packets on their way
		q1wmr::Exposures exposures;
		q1wmr::LedLevel brightness; // SAFETY: no pulsing light, see there
		CtlRing ring;
		uint8_t cmdCounter = 0, syncCounter = 1;
		int64_t lastKeepalive = 0, lastFrames = 0;
		int trains = 0, acked = 0, reports = 0; // since the last log line
		uint8_t lastTrain = 0;
		q1wmr::RestDetector rest;
		bool asleep = false; // no flash and no fast polling: the firmware ignores them
		int64_t statAt = NowNs();
		double gravity = 9.81; // the accelerometer's 1 g, followed at rest (its calibration is not exact)
		while (!g_stop) {
			const uint32_t pulse = __atomic_load_n(&slot->led_pulse, __ATOMIC_ACQUIRE);
			if (!pulse || asleep)
				brightness.Dark(NowNs());
			if (pulse && ring.Poll(exposures))
				lastFrames = NowNs();
			if (const int64_t t = NowNs(); pulse && t - lastFrames < 500000000) {
				// the driver's, from what the cameras see (wmr_leds.h, Phase), else the measured one
				const int16_t asked = __atomic_load_n(&g_shm->led_phase_us[hand], __ATOMIC_ACQUIRE);
				const int32_t offsetUs = asked < 0 && asked > -30000 ? asked : (int32_t)(kLedPhaseNs / 1000);
				const int64_t next = exposures.Due(t, (int64_t)offsetUs * 1000);
				uint64_t us;
				int64_t off, unsure = INT64_MAX;
				clock.Offset(t, off, &unsure);
				if (!asleep && next && window.Ready(cmdCounter, t) &&
				    clock.ToDeviceUs(next + (int64_t)offsetUs * 1000, t, us)) {
					uint8_t pkt[12];
					brightness.Lit();
					const int lit = brightness.Next((int)std::min(pulse, 399u), t);
					clock.Sent(cmdCounter, NowNs());
					window.Sent(NowNs());
					q1wmr::LedControlPacket(pkt, cmdCounter++, syncCounter, lit, us,
					                        unsure < kClockSureNs ? kLedWidthUs : kLedWidthUnsureUs);
					trains++;
					syncCounter = syncCounter == 3 ? 1 : syncCounter + 1;
					if (write(fd, pkt, sizeof(pkt)) == (ssize_t)sizeof(pkt)) {
						const uint32_t k = __atomic_load_n(&slot->led_sent_count, __ATOMIC_RELAXED);
						slot->led_sent[k % Q1WMR_LED_RING] = q1wmr_led_sent{next, offsetUs, (uint32_t)lit};
						__atomic_store_n(&slot->led_sent_count, k + 1, __ATOMIC_RELEASE);
						__atomic_store_n(&slot->led_exposure_ns, next, __ATOMIC_RELEASE);
					}
				}
			}
			// the time sync (report 0x05, Monado's keepalive): also what makes the chip fetch the next report
			const bool fast = pulse && !asleep && NowNs() - lastFrames < 500000000;
			if (pulse && NowNs() - lastKeepalive > (fast ? kPollNs - 500000 : 125000000) &&
			    window.Ready(cmdCounter, NowNs())) {
				const uint8_t k[2] = {0x05, cmdCounter};
				clock.Sent(cmdCounter++, NowNs());
				window.Sent(NowNs());
				if (write(fd, k, sizeof(k)) < 0)
					break;
				lastKeepalive = NowNs();
			}
			// a vibration asked by the driver: start it now, stop it when its time is up
			const uint32_t hs = __atomic_load_n(&slot->haptic_seq, __ATOMIC_ACQUIRE);
			if (hs != hapticSeq) {
				hapticSeq = hs;
				const float amp = slot->haptic_amplitude, secs = slot->haptic_seconds;
				uint8_t rep[3];
				HapticReport(rep, secs > 0 ? amp : 0);
				if (write(fd, rep, sizeof(rep)) == (ssize_t)sizeof(rep) && rep[1] == 3)
					hapticEnd = NowNs() + (int64_t)(std::min(secs, 5.0f) * 1e9);
				else
					hapticEnd = 0;
			}
			if (hapticEnd && NowNs() >= hapticEnd) {
				uint8_t rep[3];
				HapticReport(rep, 0);
				if (write(fd, rep, sizeof(rep)) < 0)
					break;
				hapticEnd = 0;
			}
			int n = Read(hapticEnd || fast ? 5 : pulse ? 33 : 500);
			if (n < 0)
				break;
			if (n == 0 || !ParseInput(kind, buf, n, &in))
				continue;
			const int64_t now = NowNs();
			clock.Report(buf, now);
			window.Report(buf);
			reports++;
			if ((buf[39] >> 4 & 3) != lastTrain)
				lastTrain = buf[39] >> 4 & 3, acked++;
			if (now - statAt > 30000000000ll) {
				int64_t off, err = 0;
				if (trains && clock.Offset(now, off, &err))
					Log("q1wmrd: %s: %.0f reports/s, %d flash trains sent, %d set, clock known to %.2f ms, drift %.1f us/s",
					    hand ? "right" : "left", reports / 30.0, trains, acked, err * 1e-6, clock.Drift());
				trains = acked = reports = 0, statAt = now;
			}
			const bool off = SensorsOff(in); // no motion to read: it lies where it was, turned as it was
			double acc[3], gyro[3];
			Calibrate(cfg.imu.acc, in.acc, kAccScale, acc);
			Calibrate(cfg.imu.gyro, in.gyro, kGyroScale, gyro);
			// the controller's own clock (100 ns ticks) for the step; the host's when it looks wrong
			double dt = (uint32_t)(in.ticks - lastTicks) * 1e-7;
			if (samples && rest.Update(dt, off) != asleep) {
				asleep = !asleep;
				Log("q1wmrd: %s controller %s", hand ? "right" : "left", asleep ? "at rest" : "awake");
			}
			if (!samples || dt <= 0 || dt > 0.1)
				dt = samples && now > lastNs ? std::min((now - lastNs) * 1e-9, 0.1) : 0.0;
			lastTicks = in.ticks;
			lastNs = now;
			if (!off)
				fusion.Update(gyro, acc, dt);
			samples++;
			double w[3];
			const double on = off ? 0 : 1;
			const double g[3] = {on * (gyro[0] - fusion.bias[0]), on * (gyro[1] - fusion.bias[1]), on * (gyro[2] - fusion.bias[2])};
			fusion.ToWorld(g, w);
			// the acceleration without gravity, for driver_quest1's filter (wmr_fusion.h)
			const double an = sqrt(acc[0] * acc[0] + acc[1] * acc[1] + acc[2] * acc[2]);
			if (g[0] * g[0] + g[1] * g[1] + g[2] * g[2] < 0.05 * 0.05 && fabs(an - 9.81) < 0.5)
				gravity += (an - gravity) * 0.01;
			double la[3];
			fusion.ToWorld(acc, la);
			la[1] -= gravity;
			if (off)
				la[0] = la[1] = la[2] = 0;
			// the sample's own time: the controller's clock, not the report's arrival
			int64_t sampleNs = now;
			if (clock.LastSampleNs(now, sampleNs))
				sampleNs += kSampleLateNs;
			WriteSlot(hand, [&](q1wmr_controller *c) {
				c->connected = fusion.started ? 1 : 0;
				c->kind = kind;
				c->asleep = asleep;
				c->buttons = in.buttons;
				c->time_ns = sampleNs;
				if (fusion.started) {
					q1wmr_imu_sample &m = c->imu[c->imu_count % Q1WMR_IMU_RING];
					m.time_ns = sampleNs;
					for (int i = 0; i < 4; i++)
						m.q[i] = (float)fusion.q[i];
					for (int i = 0; i < 3; i++)
						m.lin_acc[i] = (float)la[i], m.gyro[i] = (float)g[i];
					c->imu_count++;
				}
				for (int i = 0; i < 4; i++)
					c->q[i] = (float)fusion.q[i];
				for (int i = 0; i < 3; i++)
					c->ang_vel[i] = (float)w[i];
				c->trigger = in.trigger;
				c->squeeze = in.squeeze;
				c->stick[0] = in.stick[0];
				c->stick[1] = in.stick[1];
				c->pad[0] = in.pad[0];
				c->pad[1] = in.pad[1];
				c->battery = in.battery;
				c->samples = samples;
			});
		}
		Log("q1wmrd: %s: %s controller gone", node.c_str(), hand ? "right" : "left");
		close(fd);
		return true;
	}
};

static void ControllerThread(Controller c)
{
	// SCHED_FIFO 20: each report read at once, whatever else runs on CPUs 4-7 (below Steam Link VR's 40, Meta's tracking at
	// 48 and up and Monado). As a normal thread (nice -5) it read late while the headset was loaded, its IMU samples came
	// late to the driver's filter, and the flash trains, timed from the reports, missed the cameras (2026-12-20). It sleeps
	// in read() and takes a few percent of a core.
	sched_param sp{};
	sp.sched_priority = 20;
	if (int e = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp))
		Log("q1wmrd: SCHED_FIFO 20: %s, left a normal thread", strerror(e));
	const bool started = c.kind == Q1WMR_KIND_SENSE ? c.RunSense() : c.Run();
	WriteSlot(c.hand, [](q1wmr_controller *s) { s->connected = 0; });
	std::lock_guard<std::mutex> l(g_lock);
	if (started)
		g_retries.Started(c.connection);
	else if (!g_stop)
		Log("q1wmrd: %s: %s controller: start failed, tried again in %d s", c.node.c_str(), c.hand ? "right" : "left",
		    g_retries.Failed(c.connection, NowNs()));
	g_busy.erase(c.node);
	g_handOwner[c.hand].clear();
}

// --- discovery ---------------------------------------------------------------------------------------------------

static std::string ReadFile(const std::string &path)
{
	std::string s;
	if (FILE *f = fopen(path.c_str(), "r")) {
		char b[1024];
		size_t n;
		while ((n = fread(b, 1, sizeof(b), f)) > 0)
			s.append(b, n);
		fclose(f);
	}
	return s;
}

static std::string Field(const std::string &text, const char *key)
{
	size_t p = text.find(key);
	if (p == std::string::npos)
		return "";
	p += strlen(key);
	return text.substr(p, text.find('\n', p) - p);
}

static void Scan()
{
	DIR *d = opendir("/sys/class/hidraw");
	if (!d)
		return;
	while (dirent *e = readdir(d)) {
		if (strncmp(e->d_name, "hidraw", 6) != 0)
			continue;
		const std::string node = e->d_name;
		const std::string ev = ReadFile("/sys/class/hidraw/" + node + "/device/uevent");
		unsigned bus = 0, vendor = 0, product = 0;
		if (sscanf(Field(ev, "HID_ID=").c_str(), "%x:%x:%x", &bus, &vendor, &product) != 3 || bus != 0x05)
			continue;
		const uint32_t kind = KindOf((uint16_t)vendor, (uint16_t)product);
		if (!kind)
			continue;
		const std::string name = Field(ev, "HID_NAME=");
		const int hand = kind == Q1WMR_KIND_SENSE ? product == q1sense::kProductRight
		                 : name.find("Left") != std::string::npos ? 0 : name.find("Right") != std::string::npos ? 1 : -1;
		if (hand < 0)
			continue;
		char link[256];
		const ssize_t len = readlink(("/sys/class/hidraw/" + node + "/device").c_str(), link, sizeof(link));
		const std::string connection = len > 0 ? std::string(link, (size_t)len) : node;
		std::lock_guard<std::mutex> l(g_lock);
		if (g_busy.count(node) || !g_handOwner[hand].empty() || !g_retries.Due(connection, NowNs()))
			continue;
		g_busy.insert(node);
		g_handOwner[hand] = node;
		Controller c;
		c.node = node;
		c.connection = connection;
		c.kind = kind;
		c.hand = hand;
		std::thread(ControllerThread, c).detach();
	}
	closedir(d);
}

//! Paired WMR controllers not yet Trusted in BlueZ's store (/var/lib/bluetooth/<adapter>/<device>/info) get
//! `bluetoothctl trust`. Read from the files: no D-Bus client needed for a check every few seconds.
static void TrustPaired()
{
	DIR *a = opendir("/var/lib/bluetooth");
	if (!a)
		return;
	while (dirent *ad = readdir(a)) {
		if (ad->d_name[0] == '.')
			continue;
		const std::string adir = std::string("/var/lib/bluetooth/") + ad->d_name;
		DIR *dd = opendir(adir.c_str());
		if (!dd)
			continue;
		while (dirent *de = readdir(dd)) {
			if (strlen(de->d_name) != 17 || de->d_name[2] != ':')
				continue; // device addresses only (not "cache", "settings")
			const std::string info = ReadFile(adir + "/" + de->d_name + "/info");
			unsigned vendor = (unsigned)atoi(Field(info, "\nVendor=").c_str());
			unsigned product = (unsigned)atoi(Field(info, "\nProduct=").c_str());
			if (!KindOf((uint16_t)vendor, (uint16_t)product) || Field(info, "\nTrusted=") != "false" ||
			    info.find("[LinkKey]") == std::string::npos)
				continue;
			pid_t pid = fork();
			if (pid == 0) {
				int nul = open("/dev/null", O_WRONLY);
				dup2(nul, 1);
				dup2(nul, 2);
				// (bluetoothctl waits for bluetoothd for ever when it is down, and this loop, which also finds the
				// controllers, with it: the alarm outlives the exec)
				alarm(10);
				execlp("bluetoothctl", "bluetoothctl", "trust", de->d_name, (char *)nullptr);
				_exit(127);
			}
			if (pid > 0) {
				int st = 0;
				waitpid(pid, &st, 0);
				Log("q1wmrd: a paired WMR controller marked trusted (%s)",
				    WIFEXITED(st) && WEXITSTATUS(st) == 0 ? "ok" : "failed");
			}
		}
		closedir(dd);
	}
	closedir(a);
}

static void OnSignal(int) { g_stop = true; }

int main()
{
	signal(SIGTERM, OnSignal);
	signal(SIGINT, OnSignal);
	signal(SIGPIPE, SIG_IGN);
	if (!OpenShm())
		return 1;
	Log("q1wmrd: started");
	for (int tick = 0; !g_stop; tick++) {
		Scan();
		if (tick % 5 == 0)
			TrustPaired();
		sleep(1);
	}
	for (int h = 0; h < 2; h++)
		WriteSlot(h, [](q1wmr_controller *s) { s->connected = 0; });
	usleep(600000); // the controller threads see g_stop within one read (500 ms)
	return 0;
}
