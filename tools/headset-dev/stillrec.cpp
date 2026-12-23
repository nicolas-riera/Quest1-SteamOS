// SPDX-License-Identifier: MIT
/*
 * TEST ONLY. stillrec: the controllers' turn rate and tilt, recorded to set and check the figures of "put down or in a
 * hand" (src/steamvr-quest1/hand_hold.h, Motion). Read only: it maps q1trackd's and q1wmrd's shared memory and changes
 * nothing in the session.
 *
 *   stillrec record SECONDS OUT.csv   (on the headset, at most 120 s)
 *   stillrec stats IN.csv             (anywhere: each second, the figures of the last two and the verdict)
 *
 * Lines: source (touch, wmr), hand (0 left, 1 right), seconds, turn rate x y z (rad/s), up in the controller's frame
 * x y z. A WMR controller gives its IMU samples; a Touch one Meta's pose of it, as the driver gets it (none while the
 * cameras have not seen it or it sleeps). A recording is motion data: keep it out of the repository.
 *
 * aarch64-linux-gnu-g++ -std=c++17 -O2 -static tools/headset-dev/stillrec.cpp -o stillrec
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../../src/q1track/q1track_shm.h"
#include "../../src/q1wmr/q1wmr_shm.h"
#include "../../src/steamvr-quest1/hand_hold.h"

static double NowS()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

static const void *Map(const char *path, size_t size)
{
	const int fd = open(path, O_RDONLY);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) || (size_t)st.st_size < size) {
		if (fd >= 0)
			close(fd);
		return nullptr;
	}
	void *p = mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	return p == MAP_FAILED ? nullptr : p;
}

//! A consistent copy under the writer's seqlock
template <class T> static bool Copy(const T &from, const volatile uint32_t &seq, T &out)
{
	for (int i = 0; i < 100; i++) {
		const uint32_t a = __atomic_load_n(&seq, __ATOMIC_ACQUIRE);
		memcpy((void *)&out, (const void *)&from, sizeof(T));
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (!(a & 1) && a == __atomic_load_n(&seq, __ATOMIC_ACQUIRE))
			return true;
		usleep(100);
	}
	return false;
}

//! The world's up in the controller's frame, from its orientation (controller to world)
static void Up(double w, double x, double y, double z, double up[3])
{
	up[0] = 2 * (x * y + w * z), up[1] = 1 - 2 * (x * x + z * z), up[2] = 2 * (y * z - w * x);
}

static void Line(FILE *f, const char *src, int h, double t, const float w[3], const double up[3])
{
	fprintf(f, "%s %d %.6f %.5f %.5f %.5f %.6f %.6f %.6f\n", src, h, t, w[0], w[1], w[2], up[0], up[1], up[2]);
}

static int Record(double seconds, const char *path)
{
	const q1track_shm *track = (const q1track_shm *)Map(Q1TRACK_SHM_PATH, sizeof(q1track_shm));
	const q1wmr_shm *wmr = (const q1wmr_shm *)Map(Q1WMR_SHM_PATH, sizeof(q1wmr_shm));
	FILE *f = fopen(path, "w");
	if (!f || (!track && !wmr)) {
		fprintf(stderr, "stillrec: nothing to read, or %s cannot be written\n", path);
		return 1;
	}
	static q1track_shm tc;
	static q1wmr_controller wc;
	int64_t touchSeen[2] = {};
	uint32_t wmrSeen[2] = {};
	bool wmrFirst[2] = {true, true};
	unsigned lines = 0;
	const double start = NowS(), end = start + (seconds > 120 ? 120 : seconds);
	while (NowS() < end) {
		if (track && track->magic == Q1TRACK_MAGIC && Copy(*track, track->seq, tc))
			for (int h = 0; h < 2; h++) {
				const q1track_pose &p = tc.controller[h].pose;
				if (!tc.controller[h].connected || !p.valid || p.sample_ns == touchSeen[h])
					continue;
				touchSeen[h] = p.sample_ns;
				double up[3];
				Up(p.orientation[3], p.orientation[0], p.orientation[1], p.orientation[2], up);
				Line(f, "touch", h, p.sample_ns * 1e-9, p.angular_velocity, up), lines++;
			}
		if (wmr && wmr->magic == Q1WMR_SHM_MAGIC)
			for (int h = 0; h < 2; h++) {
				if (!Copy(wmr->hand[h], wmr->hand[h].seq, wc) || !wc.connected)
					continue;
				if (wmrFirst[h] || wc.imu_count - wmrSeen[h] > Q1WMR_IMU_RING)
					wmrSeen[h] = wc.imu_count, wmrFirst[h] = false;
				for (; wmrSeen[h] != wc.imu_count; wmrSeen[h]++) {
					const q1wmr_imu_sample &m = wc.imu[wmrSeen[h] % Q1WMR_IMU_RING];
					double up[3];
					Up(m.q[0], m.q[1], m.q[2], m.q[3], up);
					Line(f, "wmr", h, m.time_ns * 1e-9, m.gyro, up), lines++;
				}
			}
		usleep(4000);
	}
	fclose(f);
	printf("%u samples in %s\n", lines, path);
	return 0;
}

static int Stats(const char *path)
{
	FILE *f = fopen(path, "r");
	if (!f) {
		fprintf(stderr, "stillrec: cannot read %s\n", path);
		return 1;
	}
	struct Dev
	{
		q1hand::Motion m;
		double first = 0, next = 0;
		int moving = 0, windows = 0;
		double rms = 0, wander = 0, mean = 0; // the worst of all windows
	};
	std::map<std::string, Dev> devs;
	char src[8];
	int h;
	double t, w[3], up[3];
	while (fscanf(f, "%7s %d %lf %lf %lf %lf %lf %lf %lf", src, &h, &t, &w[0], &w[1], &w[2], &up[0], &up[1], &up[2]) == 9) {
		const std::string name = std::string(src) + (h ? " right" : " left");
		Dev &d = devs[name];
		if (!d.first)
			d.first = t, d.next = t + q1hand::kWindowS;
		d.m.Add(t, w, up);
		if (t < d.next)
			continue;
		d.next += 1;
		const q1hand::Stillness s = d.m.At(t);
		if (!s.known)
			continue;
		printf("%-11s %6.1f s: rms %.3f mean %.3f rad/s, tilt %.2f deg: %s\n", name.c_str(), t - d.first, s.rms, s.mean,
		       s.wanderDeg, s.moving ? "in a hand" : "lying");
		d.windows++, d.moving += s.moving;
		d.rms = s.rms > d.rms ? s.rms : d.rms;
		d.mean = s.mean > d.mean ? s.mean : d.mean;
		d.wander = s.wanderDeg > d.wander ? s.wanderDeg : d.wander;
	}
	fclose(f);
	for (auto &p : devs)
		printf("%s: %d of %d windows in a hand; highest rms %.3f, mean %.3f rad/s, tilt %.2f deg\n", p.first.c_str(),
		       p.second.moving, p.second.windows, p.second.rms, p.second.mean, p.second.wander);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 4 && !strcmp(argv[1], "record"))
		return Record(atof(argv[2]), argv[3]);
	if (argc == 3 && !strcmp(argv[1], "stats"))
		return Stats(argv[2]);
	fprintf(stderr, "usage: stillrec record SECONDS OUT.csv | stillrec stats IN.csv\n");
	return 2;
}
