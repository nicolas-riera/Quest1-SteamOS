// The floor finder (../steamvr-quest1/floor_height.h) on rendered camera pictures through the real dense stereo, so with the
// stereo's own gaps, wrong matches and biases (test_floor_height.cpp has them made up). synth_scene.h's room, its floor 1.5
// units under the world's origin; no headset, no calibration needed (NominalCalibration unless QUEST1_CAMERA_CALIB).
//
//   g++ -std=gnu++17 -O2 -I/root/openvr-sdk/headers -o floor_eval floor_eval.cpp ../steamvr-quest1/stereo_dense.cpp && ./floor_eval [updates=120]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../steamvr-quest1/floor_height.h"
#include "../steamvr-quest1/stereo_dense.h"
#include "camcalib.h"
#include "synth_scene.h"

struct Run
{
	const char *name;
	double eyes;               //!< above the floor
	double x, z;               //!< where the head is
	double yawFrom, yawTo;     //!< degrees to the left of straight ahead, looked at back and forth
	double pitchFrom, pitchTo; //!< degrees, down negative
	bool office;
	double contrast, noise;
};

static Pose LookPose(double yawDeg, double pitchDeg, V3 t)
{
	const double y = yawDeg * M_PI / 180, p = pitchDeg * M_PI / 180, cy = cos(y), sy = sin(y), cp = cos(p), sp = sin(p);
	Pose pose;
	const double R[9] = {cy, sy * sp, sy * cp, 0, cp, -sp, -sy, cy * sp, cy * cp}; // Ry(yaw) Rx(pitch)
	memcpy(pose.R, R, sizeof(R));
	pose.t = t;
	return pose;
}

int main(int argc, char **argv)
{
	const int updates = argc > 1 ? atoi(argv[1]) : 120;
	std::vector<CamModel> cams(4);
	for (int i = 0; i < 4; i++)
		cams[i].id = i;
	LoadCalibration(cams);
	if (!cams[0].calibrated)
		NominalCalibration(cams);
	auto project = [](CamModel c) {
		return [c](const double p[3], double &px, double &py) {
			double q[3] = {p[0] - c.t[0], p[1] - c.t[1], p[2] - c.t[2]}, d[3];
			for (int i = 0; i < 3; i++)
				d[i] = c.R[0][i] * q[0] + c.R[1][i] * q[1] + c.R[2][i] * q[2];
			return d[2] > 0 && c.Project(d, px, py);
		};
	};
	StereoDenseRig bottom, top;
	auto configure = [&](StereoDenseRig &r, int l, int rr, const StereoDenseRig::Params &p) { // as camera.cpp SetupDense
		if (cams[l].t[0] > cams[rr].t[0])
			std::swap(l, rr);
		const CamModel &a = cams[l], &b = cams[rr];
		double v[3];
		for (int i = 0; i < 3; i++)
			v[i] = a.R[i][2] + b.R[i][2];
		if (&r == &bottom)
			BottomPairView(v);
		return r.Configure(p, project(a), project(b), a.t, b.t, v, a.w, a.h);
	};
	StereoDenseRig::Params bp, tp;
	tp.rectW = 96;
	if (!configure(bottom, 0, 2, bp) || !configure(top, 1, 3, tp))
		return 1;
	const Run runs[] = {
	    {"standing, looking around", 1.5, 0, 0.3, -70, 70, -10, -55, false, 1, 2},
	    {"standing, poor carpet, noisy", 1.5, 0, 0.3, -70, 70, -10, -55, false, 0.5, 3},
	    {"seated by the table, looking at it", 1.15, 0, -0.2, -25, 25, -15, -50, false, 1, 2},
	    {"seated by the table, looking around", 1.15, 0, -0.2, -180, 180, -20, -65, false, 1, 2},
	    {"standing at the table", 1.5, 0, -0.3, -20, 20, -35, -70, false, 1, 2},
	    {"seated at a white desk (office)", 1.3, 0.3, 0.0, -30, 30, -10, -50, true, 1, 2},
	    {"office, turning round", 1.3, 0.3, 0.1, -180, 180, -20, -65, true, 1, 2},
	    {"tall, standing, small glance down", 1.85, -0.5, 0.5, -15, 15, -30, -45, false, 1, 2},
	};
	for (const Run &run : runs) {
		Scene sc;
		sc.contrast = run.contrast;
		sc.office = run.office;
		StereoDense grid;
		StereoDense::Params gp;
		grid.Configure(gp);
		grid.AddRig(&bottom), grid.AddRig(&top);
		floorheight::Finder finder;
		floorheight::Result r;
		Rng rng;
		std::vector<uint8_t> img[4];
		printf("%-40s", run.name);
		int decisions = 0;
		for (int k = 0; k < updates && !finder.Done(); k++) {
			const double a = fabs(fmod(k * 0.05, 2.0) - 1), b = fabs(fmod(k * 0.23, 2.0) - 1);
			const V3 head = {run.x + 0.03 * rng.G(), run.eyes - 1.5 + 0.01 * rng.G(), run.z + 0.03 * rng.G()};
			const Pose pose = LookPose(run.yawFrom + (run.yawTo - run.yawFrom) * a, run.pitchFrom + (run.pitchTo - run.pitchFrom) * b, head);
			const bool doTop = k % 2 == 0;
			for (int i = 0; i < 4; i++)
				if (doTop || !(i & 1))
					RenderCam(sc, cams[i], pose, run.noise, i >= 2 ? 0.92 : 1.0, img[i], rng);
			bottom.Compute(img[0].data(), img[2].data(), 640);
			if (doTop)
				top.Compute(img[1].data(), img[3].data(), 640);
			grid.SetRigFresh(1, doTop);
			double m[12];
			pose.M34(m);
			grid.SetPose(m);
			grid.Update(0.2);
			if (finder.Add(m, grid, r)) {
				decisions++;
				printf("%sfloor %+.1f cm (head %.2f, %.1f m2, update %d)", decisions > 1 ? ", then " : "", (r.y + 1.5) * 100, r.head,
				       r.area, k + 1);
			}
		}
		printf("%s\n", decisions ? "" : "undecided");
		fflush(stdout);
	}
	return 0;
}
