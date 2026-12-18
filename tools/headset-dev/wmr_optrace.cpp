// wmr_optrace: runs the WMR optical tracker (src/steamvr-quest1/wmr_track.h) on the live CONTROLLER frames with the
// headset still (its head frame taken for the world), and prints each frame set: blobs per camera, and per controller
// found or not, LEDs explained / expected, RMS, position. For finding why a controller is lost (docs/wmr-controllers.md).
// Needs the driver running (it asks q1wmrd for the LED timing) or another reader of the ring; reads q1wmrd's shared memory
// for the IMU and the LEDs.
//
// Build on the headset: g++ -std=c++17 -O2 -I../../src/steamvr-quest1 -I../../src/q1wmr -o wmr_optrace wmr_optrace.cpp
// Run: wmr_optrace [frame sets, default 60]
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "q1json.h"
#include "q1wmr_shm.h"
#include "quest1_camera_ring.h"
#include "wmr_track.h"

using namespace q1opt;

static int64_t NowNs()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static bool LoadCams(Camera cams[4], bool ok[4])
{
	q1json::Json root;
	if (!q1json::ParseJsonFile("/run/q1track/calibration/camera_calibration_v2.json", root) &&
	    !q1json::ParseJsonFile("/persist/calibration/camera_calibration_v2.json", root))
		return false;
	const q1json::Json *list = root.Get("CameraCalibration");
	if (!list || list->type != q1json::Json::Arr)
		return false;
	for (const q1json::Json &e : list->arr) {
		const q1json::Json *id = e.Get("Id"), *pj = e.Get("Projection"), *dj = e.Get("Distortion"), *dfc = e.Get("DeviceFromCamera");
		int i = !id ? -1 : id->type == q1json::Json::Num ? (int)id->num : atoi(id->str.c_str());
		double proj[3], dist[8], m[16];
		if (i < 0 || i > 3 || !pj || !dj || !dfc || !pj->Get("Coefficients") || !dj->Get("Coefficients") ||
		    !pj->Get("Coefficients")->Numbers(proj, 3) || !dj->Get("Coefficients")->Numbers(dist, 8) || !dfc->Numbers(m, 16))
			continue;
		Camera &c = cams[i];
		c.f = proj[0], c.cx = proj[1], c.cy = proj[2];
		for (int k = 0; k < 6; k++)
			c.k[k] = dist[k];
		c.p[0] = dist[6], c.p[1] = dist[7];
		for (int r = 0; r < 3; r++)
			for (int k = 0; k < 3; k++)
				c.R.m[r][k] = m[r * 4 + k];
		c.t = V3(m[3], m[7], m[11]);
		ok[i] = true;
	}
	return true;
}

int main(int argc, char **argv)
{
	const int count = argc > 1 ? atoi(argv[1]) : 60;
	Camera cams[4];
	bool camOk[4] = {};
	if (!LoadCams(cams, camOk)) {
		fprintf(stderr, "no camera calibration\n");
		return 1;
	}
	int fd = open(Q1CAM_CTL_RING_PATH, O_RDONLY), wfd = open(Q1WMR_SHM_PATH, O_RDONLY);
	struct stat st;
	if (fd < 0 || wfd < 0 || fstat(fd, &st))
		return 1;
	const uint8_t *base = (const uint8_t *)mmap(nullptr, st.st_size, PROT_READ, MAP_SHARED, fd, 0);
	const q1cam_ring_header *h = (const q1cam_ring_header *)base;
	const q1wmr_shm *shm = (const q1wmr_shm *)mmap(nullptr, sizeof(q1wmr_shm), PROT_READ, MAP_SHARED, wfd, 0);
	Tracker tr;
	uint32_t last = h->write_count;
	std::vector<Blob> blobs;
	for (int n = 0; n < count;) {
		usleep(3000);
		const uint32_t wc = h->write_count;
		if (wc == last)
			continue;
		last = wc;
		const uint32_t k = (wc - 1) % h->slot_count;
		const q1cam_ring_slot &s = h->slot[k];
		if (s.frame_type != Q1CAM_FRAME_CONTROLLER)
			continue;
		const int64_t t0 = NowNs();
		std::vector<View> views;
		printf("%3d blobs", n);
		for (uint32_t c = 0; c < s.ncams; c++) {
			const q1cam_ring_cam &rc = s.cam[c];
			if (!rc.present || rc.cam_id > 3 || !camOk[rc.cam_id])
				continue;
			FindBlobs(base + h->header_size + (size_t)k * h->slot_bytes + rc.offset, 640, 480, rc.stride, 64, 300, blobs);
			View v;
			v.centre = cams[rc.cam_id].t, v.worldFromCam = cams[rc.cam_id].R, v.cam = &cams[rc.cam_id], v.f = cams[rc.cam_id].f;
			v.blobs = blobs;
			for (const Blob &b : blobs)
				v.rays.push_back(v.worldFromCam * cams[rc.cam_id].Unproject(b.x, b.y));
			printf(" c%u:%zu", rc.cam_id, blobs.size());
			views.push_back(v);
		}
		HandInput in[2];
		for (int hd = 0; hd < 2; hd++) {
			const q1wmr_controller &c = shm->hand[hd];
			if (!c.connected)
				continue;
			const double q[4] = {c.q[0], c.q[1], c.q[2], c.q[3]};
			in[hd].imu = FromQuat(q);
			in[hd].connected = true;
			for (uint32_t i = 0; i < c.led_count && i < Q1WMR_MAX_LEDS; i++) {
				Led l;
				l.pos = V3(c.led_pos[i][0], c.led_pos[i][1], c.led_pos[i][2]);
				l.normal = V3(c.led_normal[i][0], c.led_normal[i][1], c.led_normal[i][2]).Unit();
				in[hd].leds.push_back(l);
			}
		}
		const bool was[2] = {tr.Fix(0).valid, tr.Fix(1).valid};
		tr.Step(views, in, s.capture_mono_ns);
		const double ms = (NowNs() - t0) * 1e-6;
		for (int hd = 0; hd < 2; hd++) {
			const HandFix &f = tr.Fix(hd);
			const bool now = f.valid && f.captureNs == s.capture_mono_ns;
			if (now)
				printf(" | %c %s %d in %.2f px (%.3f %.3f %.3f) peak %.0f", hd ? 'R' : 'L', was[hd] ? "track" : "FOUND", f.inliers,
				       f.rmsPx, f.pose.p.x, f.pose.p.y, f.pose.p.z, f.peak);
			else
				printf(" | %c - (%s: %d of %d, %.2f px)", hd ? 'R' : 'L', was[hd] ? "track" : "search", tr.LastTry(hd).inliers,
				       tr.LastTry(hd).expected, tr.LastTry(hd).rmsPx);
		}
		printf(" | %.1f ms\n", ms);
		n++;
	}
	return 0;
}
