// posecheck: the HMD's pose in SteamVR's standing and raw spaces (averaged over 1 s), the play area, the standing
// zero pose: to compare the room across restarts with the headset lying still
#include <openvr.h>
#include <cmath>
#include <cstdio>
#include <unistd.h>
static void pr(const char *n, const vr::HmdMatrix34_t &m)
{
	double yaw = atan2(-m.m[2][0], m.m[2][2]) * 180 / M_PI;
	printf("%s pos %+.4f %+.4f %+.4f yaw %+.2f\n", n, m.m[0][3], m.m[1][3], m.m[2][3], yaw);
}
int main()
{
	vr::EVRInitError e = vr::VRInitError_None;
	vr::VR_Init(&e, vr::VRApplication_Background);
	if (e) { printf("init %d\n", e); return 1; }
	for (int u = 0; u < 2; u++) {
		vr::ETrackingUniverseOrigin uo = u ? vr::TrackingUniverseRawAndUncalibrated : vr::TrackingUniverseStanding;
		double s[5] = {0}; int n = 0; vr::HmdMatrix34_t last{}; // (the yaw by its sine and cosine: around 180 degrees its mean is not the angles')
		for (int i = 0; i < 20; i++) {
			vr::TrackedDevicePose_t p[1];
			vr::VRSystem()->GetDeviceToAbsoluteTrackingPose(uo, 0, p, 1);
			if (p[0].bPoseIsValid) {
				last = p[0].mDeviceToAbsoluteTracking;
				for (int k = 0; k < 3; k++) s[k] += last.m[k][3];
				const double yaw = atan2(-last.m[2][0], last.m[2][2]);
				s[3] += sin(yaw), s[4] += cos(yaw); n++;
			}
			usleep(50000);
		}
		if (n) printf("%s pos %+.4f %+.4f %+.4f yaw %+.2f (%d)\n", u ? "raw     " : "standing", s[0]/n, s[1]/n, s[2]/n, atan2(s[3], s[4]) * 180 / M_PI, n);
		else printf("%s no valid pose\n", u ? "raw" : "standing");
	}
	vr::HmdMatrix34_t z;
	if (vr::VRChaperoneSetup() && vr::VRChaperoneSetup()->GetWorkingStandingZeroPoseToRawTrackingPose(&z)) pr("zero->raw", z);
	float w = 0, h = 0;
	vr::VRChaperone()->GetPlayAreaSize(&w, &h);
	printf("play area %.2f x %.2f, calibration state %d\n", w, h, vr::VRChaperone()->GetCalibrationState());
	vr::VR_Shutdown();
}
