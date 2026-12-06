// ctrlpred: how well SteamVR predicts the right controller's orientation from the driver's angular velocity. Every
// 5 ms for SECS seconds it asks the pose predicted AHEAD seconds from now, and compares the orientation it got for a
// time with the pose SteamVR gives when that time comes (the angle between them). With a controller turning at a
// steady rate (fake-ctrl-spin.patch) a rate given in the right frame predicts within a degree or two; given in the
// wrong one it predicts a turn about another axis. Prints the mean, p95 and max error, and the rate SteamVR reports.
// Build on the headset: g++ -O1 -I<openvr headers> ctrlpred.cpp -o ctrlpred -L/opt/steamvr/bin/linuxarm64
//   -lopenvr_api -Wl,-rpath,/opt/steamvr/bin/linuxarm64; run as steamos: ctrlpred [SECS] [AHEAD]
#include <openvr.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <unistd.h>
#include <vector>

static double now_s()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

// the angle (deg) of the rotation between two device-to-absolute matrices
static double angle(const vr::HmdMatrix34_t &a, const vr::HmdMatrix34_t &b)
{
	double tr = 0; // trace of A^T B
	for (int i = 0; i < 3; i++)
		for (int k = 0; k < 3; k++)
			tr += a.m[k][i] * b.m[k][i];
	double c = std::max(-1.0, std::min(1.0, (tr - 1) / 2));
	return acos(c) * 180 / M_PI;
}

int main(int argc, char **argv)
{
	double secs = argc > 1 ? atof(argv[1]) : 5, ahead = argc > 2 ? atof(argv[2]) : 0.05;
	vr::EVRInitError e = vr::VRInitError_None;
	vr::VR_Init(&e, vr::VRApplication_Background);
	if (e) {
		printf("init %d\n", e);
		return 1;
	}
	vr::TrackedDeviceIndex_t dev = vr::VRSystem()->GetTrackedDeviceIndexForControllerRole(
	    vr::TrackedControllerRole_RightHand);
	if (dev == vr::k_unTrackedDeviceIndexInvalid) {
		printf("no right controller\n");
		return 1;
	}
	struct Pred
	{
		double due;
		vr::HmdMatrix34_t m;
	};
	std::deque<Pred> preds;
	std::vector<double> err;
	double rate = 0;
	int rates = 0;
	const double end = now_s() + secs;
	while (now_s() < end) {
		vr::TrackedDevicePose_t p[vr::k_unMaxTrackedDeviceCount];
		double t = now_s();
		vr::VRSystem()->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseStanding, 0, p, dev + 1);
		vr::TrackedDevicePose_t cur = p[dev];
		vr::VRSystem()->GetDeviceToAbsoluteTrackingPose(vr::TrackingUniverseStanding, ahead, p, dev + 1);
		if (cur.bPoseIsValid && p[dev].bPoseIsValid) {
			preds.push_back({t + ahead, p[dev].mDeviceToAbsoluteTracking});
			const vr::HmdVector3_t &w = cur.vAngularVelocity;
			rate += sqrt(w.v[0] * w.v[0] + w.v[1] * w.v[1] + w.v[2] * w.v[2]) * 180 / M_PI;
			rates++;
			// the prediction made for this moment (within 3 ms)
			while (!preds.empty() && preds.front().due < t - 0.003)
				preds.pop_front();
			if (!preds.empty() && preds.front().due <= t + 0.003) {
				err.push_back(angle(preds.front().m, cur.mDeviceToAbsoluteTracking));
				preds.pop_front();
			}
		}
		usleep(5000);
	}
	vr::VR_Shutdown();
	if (err.empty()) {
		printf("no valid pose pairs\n");
		return 1;
	}
	std::sort(err.begin(), err.end());
	double mean = 0;
	for (double x : err)
		mean += x;
	mean /= err.size();
	printf("%zu predictions %.0f ms ahead: error mean %.2f deg, p95 %.2f, max %.2f; reported rate %.1f deg/s\n",
	       err.size(), ahead * 1000, mean, err[err.size() * 95 / 100], err.back(), rates ? rate / rates : 0);
}
