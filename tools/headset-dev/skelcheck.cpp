// skelcheck: what an OpenVR application gets from driver_quest1's Touch devices (docs/hand-tracking.md): the poses of
// /pose/raw and, relative to it, /pose/tip, /pose/openxr_grip, /pose/openxr_aim and /pose/handgrip; the hand skeletons
// (Skeletal Input): tracking level, bone count and names, the bones in both motion ranges, the curl and splay summaries.
//
// Cross-build in WSL: aarch64-linux-gnu-g++ -std=c++17 -O2 -I/root/openvr-sdk/headers skelcheck.cpp
//   -L/root/openvr-sdk/lib/linuxarm64 -lopenvr_api -static-libstdc++ -static-libgcc -o skelcheck
// Run as steamos (like q1marker): LD_LIBRARY_PATH=/opt/steamvr/bin/linuxarm64:/opt/hybris/lib
//   LD_PRELOAD=/opt/hybris/lib/libbionictls.so ./skelcheck [seconds] [interval_s] [names]
// "skelcheck handsetting 0|1" sets driver_quest1/handTracking (the hands / controllers switch) instead.
// It writes its action manifest and Touch bindings to /tmp/skelcheck/ and runs as an overlay application.
#include <openvr.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

using namespace vr;

static const char *kManifest = R"({
	"default_bindings": [{"controller_type": "oculus_touch", "binding_url": "skelcheck_touch.json"},
	                     {"controller_type": "quest1_hmd", "binding_url": "skelcheck_hmd.json"}],
	"actions": [
		{"name": "/actions/q1/in/raw_l", "type": "pose"}, {"name": "/actions/q1/in/raw_r", "type": "pose"},
		{"name": "/actions/q1/in/tip_l", "type": "pose"}, {"name": "/actions/q1/in/tip_r", "type": "pose"},
		{"name": "/actions/q1/in/xgrip_l", "type": "pose"}, {"name": "/actions/q1/in/xgrip_r", "type": "pose"},
		{"name": "/actions/q1/in/xaim_l", "type": "pose"}, {"name": "/actions/q1/in/xaim_r", "type": "pose"},
		{"name": "/actions/q1/in/grip_l", "type": "pose"}, {"name": "/actions/q1/in/grip_r", "type": "pose"},
		{"name": "/actions/q1/in/skel_l", "type": "skeleton", "skeleton": "/skeleton/hand/left"},
		{"name": "/actions/q1/in/skel_r", "type": "skeleton", "skeleton": "/skeleton/hand/right"}
	],
	"action_sets": [{"name": "/actions/q1", "usage": "leftright"}],
	"localization": []
})";

static const char *kBindings = R"({
	"controller_type": "oculus_touch",
	"bindings": {"/actions/q1": {
		"poses": [
			{"output": "/actions/q1/in/raw_l", "path": "/user/hand/left/pose/raw"},
			{"output": "/actions/q1/in/raw_r", "path": "/user/hand/right/pose/raw"},
			{"output": "/actions/q1/in/tip_l", "path": "/user/hand/left/pose/tip"},
			{"output": "/actions/q1/in/tip_r", "path": "/user/hand/right/pose/tip"},
			{"output": "/actions/q1/in/xgrip_l", "path": "/user/hand/left/pose/openxr_grip"},
			{"output": "/actions/q1/in/xgrip_r", "path": "/user/hand/right/pose/openxr_grip"},
			{"output": "/actions/q1/in/xaim_l", "path": "/user/hand/left/pose/openxr_aim"},
			{"output": "/actions/q1/in/xaim_r", "path": "/user/hand/right/pose/openxr_aim"},
			{"output": "/actions/q1/in/grip_l", "path": "/user/hand/left/pose/handgrip"},
			{"output": "/actions/q1/in/grip_r", "path": "/user/hand/right/pose/handgrip"}
		],
		"skeleton": [
			{"output": "/actions/q1/in/skel_l", "path": "/user/hand/left/input/skeleton/left"},
			{"output": "/actions/q1/in/skel_r", "path": "/user/hand/right/input/skeleton/right"}
		]
	}}
})";

struct X
{
	double r[3][3];
	double t[3];
};

static X FromM(const HmdMatrix34_t &m)
{
	X x;
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++)
			x.r[i][j] = m.m[i][j];
		x.t[i] = m.m[i][3];
	}
	return x;
}

//! a^-1 b
static X Rel(const X &a, const X &b)
{
	X o;
	double d[3] = {b.t[0] - a.t[0], b.t[1] - a.t[1], b.t[2] - a.t[2]};
	for (int i = 0; i < 3; i++) {
		o.t[i] = a.r[0][i] * d[0] + a.r[1][i] * d[1] + a.r[2][i] * d[2];
		for (int j = 0; j < 3; j++)
			o.r[i][j] = a.r[0][i] * b.r[0][j] + a.r[1][i] * b.r[1][j] + a.r[2][i] * b.r[2][j];
	}
	return o;
}

//! rotation as intrinsic x-y-z degrees (the render models' rotate_xyz) and the total angle
static void Euler(const X &x, double *e, double *ang)
{
	const double(*m)[3] = x.r;
	e[1] = asin(std::max(-1.0, std::min(1.0, m[0][2]))) * 180 / M_PI;
	e[0] = atan2(-m[1][2], m[2][2]) * 180 / M_PI;
	e[2] = atan2(-m[0][1], m[0][0]) * 180 / M_PI;
	double tr = (m[0][0] + m[1][1] + m[2][2] - 1) / 2;
	*ang = acos(std::max(-1.0, std::min(1.0, tr))) * 180 / M_PI;
}

static void PrintRel(const char *name, const X &raw, const InputPoseActionData_t &d)
{
	if (!d.bActive || !d.pose.bPoseIsValid) {
		printf("    %-11s %s\n", name, d.bActive ? "no valid pose" : "not active");
		return;
	}
	X r = Rel(raw, FromM(d.pose.mDeviceToAbsoluteTracking));
	double e[3], a;
	Euler(r, e, &a);
	printf("    %-11s in raw: pos %+6.1f %+6.1f %+6.1f cm  rot xyz %+6.1f %+6.1f %+6.1f deg (%.1f)\n", name,
	       r.t[0] * 100, r.t[1] * 100, r.t[2] * 100, e[0], e[1], e[2], a);
}

int main(int argc, char **argv)
{
	double secs = argc > 1 ? atof(argv[1]) : 10, every = argc > 2 ? atof(argv[2]) : 1;
	bool names = argc > 3 && !strcmp(argv[3], "names");
	mkdir("/tmp/skelcheck", 0755);
	FILE *f = fopen("/tmp/skelcheck/actions.json", "w");
	if (!f)
		return 1;
	fputs(kManifest, f);
	fclose(f);
	f = fopen("/tmp/skelcheck/skelcheck_touch.json", "w");
	if (!f)
		return 1;
	fputs(kBindings, f);
	fclose(f);
	// without a binding for the headset SteamVR gave this application no input at all
	f = fopen("/tmp/skelcheck/skelcheck_hmd.json", "w");
	if (!f)
		return 1;
	fputs("{\"controller_type\": \"quest1_hmd\", \"bindings\": {\"/actions/q1\": {}}}", f);
	fclose(f);

	EVRInitError e = VRInitError_None;
	VR_Init(&e, getenv("SKEL_APPTYPE") ? (EVRApplicationType)atoi(getenv("SKEL_APPTYPE")) : VRApplication_Overlay);
	if (e) {
		printf("VR_Init %d\n", (int)e);
		return 1;
	}
	if (argc > 2 && !strcmp(argv[1], "handsetting")) { // skelcheck handsetting 0|1: driver_quest1/handTracking
		EVRSettingsError se = VRSettingsError_None;
		VRSettings()->SetBool("driver_quest1", "handTracking", atoi(argv[2]) != 0, &se);
		printf("driver_quest1/handTracking = %d (error %d)\n", atoi(argv[2]) != 0, (int)se);
		VR_Shutdown();
		return se != VRSettingsError_None;
	}
	if (argc > 4 && !strcmp(argv[1], "setbool")) { // skelcheck setbool <section> <key> 0|1
		EVRSettingsError se = VRSettingsError_None;
		VRSettings()->SetBool(argv[2], argv[3], atoi(argv[4]) != 0, &se);
		printf("%s/%s = %d (error %d)\n", argv[2], argv[3], atoi(argv[4]) != 0, (int)se);
		VR_Shutdown();
		return se != VRSettingsError_None;
	}
	if (argc > 1 && !strcmp(argv[1], "state")) { // skelcheck state: who draws the controllers now
		for (int i = 0; i < (argc > 2 ? atoi(argv[2]) : 1); i++) {
			uint32_t pid = VRCompositor()->GetCurrentSceneFocusProcess();
			char key[256] = "";
			if (pid)
				VRApplications()->GetApplicationKeyByProcessId(pid, key, sizeof(key));
			printf("scene pid %u (%s), SteamVR draws controllers %d, dashboard %d, input available %d\n", pid, key,
			       VRSystem()->IsSteamVRDrawingControllers(), VROverlay()->IsDashboardVisible(),
			       VRSystem()->IsInputAvailable());
			fflush(stdout);
			usleep(500000);
		}
		VR_Shutdown();
		return 0;
	}
	if (argc > 3 && !strcmp(argv[1], "rmkey")) { // skelcheck rmkey <section> <key>
		EVRSettingsError se = VRSettingsError_None;
		VRSettings()->RemoveKeyInSection(argv[2], argv[3], &se);
		printf("%s/%s removed (error %d)\n", argv[2], argv[3], (int)se);
		VR_Shutdown();
		return 0;
	}
	EVRInputError ie = VRInput()->SetActionManifestPath("/tmp/skelcheck/actions.json");
	if (ie)
		printf("SetActionManifestPath %d\n", (int)ie);
	VRActionSetHandle_t set = 0;
	VRInput()->GetActionSetHandle("/actions/q1", &set);
	const char *poseNames[5] = {"raw", "tip", "xgrip", "xaim", "grip"};
	const char *poseLabel[5] = {"raw", "tip", "openxr_grip", "openxr_aim", "handgrip"};
	VRActionHandle_t pose[2][5], skel[2];
	for (int h = 0; h < 2; h++) {
		char n[64];
		for (int k = 0; k < 5; k++) {
			snprintf(n, sizeof(n), "/actions/q1/in/%s_%c", poseNames[k], h ? 'r' : 'l');
			VRInput()->GetActionHandle(n, &pose[h][k]);
		}
		snprintf(n, sizeof(n), "/actions/q1/in/skel_%c", h ? 'r' : 'l');
		VRInput()->GetActionHandle(n, &skel[h]);
	}
	double t = 0;
	bool namesDone = !names;
	while (t < secs) {
		VRActiveActionSet_t as{};
		as.ulActionSet = set;
		// an overlay application gets input only at a global priority (the poses and skeletons are not taken from anyone)
		as.nPriority = k_nActionSetOverlayGlobalPriorityMin;
		EVRInputError ue = VRInput()->UpdateActionState(&as, sizeof(as), 1);
		printf("t %.1f s (UpdateActionState %d)\n", t, (int)ue);
		for (int h = 0; h < 2; h++) {
			printf("  %s hand\n", h ? "right" : "left");
			InputPoseActionData_t d[5];
			EVRInputError pe = VRInputError_None;
			for (int k = 0; k < 5; k++) {
				EVRInputError x = VRInput()->GetPoseActionDataRelativeToNow(
				    pose[h][k], TrackingUniverseStanding, 0, &d[k], sizeof(d[k]), k_ulInvalidInputValueHandle);
				if (!k)
					pe = x;
			}
			if (d[0].bActive && d[0].pose.bPoseIsValid) {
				X raw = FromM(d[0].pose.mDeviceToAbsoluteTracking);
				double eu[3], a;
				Euler(raw, eu, &a);
				printf("    raw         standing: pos %+.3f %+.3f %+.3f m  rot xyz %+6.1f %+6.1f %+6.1f deg\n", raw.t[0],
				       raw.t[1], raw.t[2], eu[0], eu[1], eu[2]);
				for (int k = 1; k < 5; k++)
					PrintRel(poseLabel[k], raw, d[k]);
			} else {
				printf("    raw %s (error %d, handle %llx)\n", d[0].bActive ? "no valid pose" : "not active", (int)pe,
				       (unsigned long long)pose[h][0]);
			}
			InputSkeletalActionData_t sd{};
			VRInput()->GetSkeletalActionData(skel[h], &sd, sizeof(sd));
			EVRSkeletalTrackingLevel lvl = VRSkeletalTracking_Estimated;
			VRInput()->GetSkeletalTrackingLevel(skel[h], &lvl);
			uint32_t nb = 0;
			VRInput()->GetBoneCount(skel[h], &nb);
			printf("    skeleton: active %d, tracking level %d, %u bones\n", sd.bActive, (int)lvl, nb);
			if (!sd.bActive)
				continue;
			if (!namesDone) {
				printf("    bones:");
				for (uint32_t b = 0; b < nb; b++) {
					char bn[64] = "";
					VRInput()->GetBoneName(skel[h], b, bn, sizeof(bn));
					printf(" %u:%s", b, bn);
				}
				printf("\n");
			}
			for (int range = 0; range < 2; range++) {
				VRBoneTransform_t bones[64];
				EVRSkeletalMotionRange mr = range ? VRSkeletalMotionRange_WithController : VRSkeletalMotionRange_WithoutController;
				EVRInputError be = VRInput()->GetSkeletalBoneData(skel[h], VRSkeletalTransformSpace_Model, mr, bones,
				                                                  nb < 64 ? nb : 64);
				if (be) {
					printf("    %s: GetSkeletalBoneData %d\n", range ? "with controller" : "without controller", (int)be);
					continue;
				}
				// model space (relative to /pose/raw): wrist and the five finger tips, cm
				const int show[6] = {1, 5, 10, 15, 20, 25};
				printf("    %-18s wrist/tips (cm):", range ? "with controller" : "without controller");
				for (int s : show)
					if ((uint32_t)s < nb)
						printf(" [%+.1f %+.1f %+.1f]", bones[s].position.v[0] * 100, bones[s].position.v[1] * 100,
						       bones[s].position.v[2] * 100);
				printf("\n");
			}
			for (int st = 0; st < 2; st++) {
				VRSkeletalSummaryData_t sum{};
				EVRInputError se = VRInput()->GetSkeletalSummaryData(
				    skel[h], st ? VRSummaryType_FromDevice : VRSummaryType_FromAnimation, &sum);
				if (se) {
					printf("    summary %s: error %d\n", st ? "from device" : "from animation", (int)se);
					continue;
				}
				printf("    summary %-14s curl %.2f %.2f %.2f %.2f %.2f  splay %.2f %.2f %.2f %.2f\n",
				       st ? "from device" : "from animation", sum.flFingerCurl[0], sum.flFingerCurl[1],
				       sum.flFingerCurl[2], sum.flFingerCurl[3], sum.flFingerCurl[4], sum.flFingerSplay[0],
				       sum.flFingerSplay[1], sum.flFingerSplay[2], sum.flFingerSplay[3]);
			}
		}
		namesDone = true;
		fflush(stdout);
		usleep((useconds_t)(every * 1e6));
		t += every;
	}
	VR_Shutdown();
	return 0;
}
