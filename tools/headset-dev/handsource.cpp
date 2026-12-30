// handsource: what SteamVR's OpenXR tells a game of each hand, free or around a controller (issue #288, docs/hand-tracking.md "2026-12-30"). Each
// hand has two trackers: one asks for unobstructed hands alone, one for any and is told which it has (XR_EXT_hand_tracking_data_source).
//
// Build on the headset (openxr, vulkan-headers and vulkan-icd-loader from pacman): g++ -std=c++17 -O1 handsource.cpp -lopenxr_loader -lvulkan -o handsource
// Run as steamos, SteamVR running with no game (it is one, with an empty picture):
//   export XR_RUNTIME_JSON=/opt/steamvr/steamxr_linuxarm64.json XDG_RUNTIME_DIR=/run/user/$(id -u) QUEST1_STEAMVR_COMPAT=1 QUEST1_VKSHIM_EMULATE=1
//   export LD_LIBRARY_PATH=/usr/local/lib/quest1-vk-steam:/opt/hybris/lib:/opt/steamvr/bin/linuxarm64 LD_PRELOAD=/opt/hybris/lib/libbionictls.so
//   timeout 90 ./handsource held|free [seconds, 20]
// "held": press and let go of buttons on both controllers all along (or lines "left trigger 1 0.5" in /tmp/quest1-ctrl-press).
// "free": both controllers put down, both hands seen (or hands-fake.py). The last line and the exit code say it:
//   0 PASS   held: never an unobstructed hand; free: unobstructed hands
//   1 FAIL   held: a free hand was given for a held controller (the fault of #288); free: none was given, or as a controller's
//   2 NOTHING SEEN   no hand of any kind: no finger moved, the hands were not seen, or SteamVR did not show this program
//   3   it could not run (the line before says what)
// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <initializer_list>
#include <unistd.h>

#include <vulkan/vulkan.h>
#define XR_USE_GRAPHICS_API_VULKAN
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#define XR(call) \
	do { \
		const XrResult r_ = (call); \
		if (XR_FAILED(r_)) { \
			fprintf(stderr, "handsource: %s: %d\n", #call, (int)r_); \
			exit(3); \
		} \
	} while (0)
#define VK(call) \
	do { \
		const VkResult r_ = (call); \
		if (r_ != VK_SUCCESS) { \
			fprintf(stderr, "handsource: %s: %d\n", #call, (int)r_); \
			exit(3); \
		} \
	} while (0)

static XrInstance xi;

template <class F> static F Proc(const char *name)
{
	F f = nullptr;
	XR(xrGetInstanceProcAddr(xi, name, (PFN_xrVoidFunction *)&f));
	return f;
}

static XrPath Path(const char *s)
{
	XrPath p;
	XR(xrStringToPath(xi, s, &p));
	return p;
}

static double Now()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

//! SteamVR takes no session without a graphics device; nothing is drawn with it
static XrGraphicsBindingVulkan2KHR Graphics(XrSystemId sys)
{
	XrGraphicsRequirementsVulkan2KHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
	XR(Proc<PFN_xrGetVulkanGraphicsRequirements2KHR>("xrGetVulkanGraphicsRequirements2KHR")(xi, sys, &req));
	XrGraphicsBindingVulkan2KHR g{XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
	VkResult vr = VK_SUCCESS;

	VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
	app.apiVersion = VK_API_VERSION_1_1;
	VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	ici.pApplicationInfo = &app;
	XrVulkanInstanceCreateInfoKHR xic{XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
	xic.systemId = sys;
	xic.pfnGetInstanceProcAddr = vkGetInstanceProcAddr;
	xic.vulkanCreateInfo = &ici;
	XR(Proc<PFN_xrCreateVulkanInstanceKHR>("xrCreateVulkanInstanceKHR")(xi, &xic, &g.instance, &vr));
	VK(vr);
	XrVulkanGraphicsDeviceGetInfoKHR gdi{XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
	gdi.systemId = sys;
	gdi.vulkanInstance = g.instance;
	XR(Proc<PFN_xrGetVulkanGraphicsDevice2KHR>("xrGetVulkanGraphicsDevice2KHR")(xi, &gdi, &g.physicalDevice));

	VkQueueFamilyProperties fam[16];
	uint32_t n = 16;
	vkGetPhysicalDeviceQueueFamilyProperties(g.physicalDevice, &n, fam);
	while (g.queueFamilyIndex < n && !(fam[g.queueFamilyIndex].queueFlags & VK_QUEUE_GRAPHICS_BIT))
		g.queueFamilyIndex++;
	const float prio = 1;
	VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
	q.queueFamilyIndex = g.queueFamilyIndex;
	q.queueCount = 1;
	q.pQueuePriorities = &prio;
	VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	dci.queueCreateInfoCount = 1;
	dci.pQueueCreateInfos = &q;
	XrVulkanDeviceCreateInfoKHR xdc{XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
	xdc.systemId = sys;
	xdc.pfnGetInstanceProcAddr = vkGetInstanceProcAddr;
	xdc.vulkanPhysicalDevice = g.physicalDevice;
	xdc.vulkanCreateInfo = &dci;
	XR(Proc<PFN_xrCreateVulkanDeviceKHR>("xrCreateVulkanDeviceKHR")(xi, &xdc, &g.device, &vr));
	VK(vr);
	return g;
}

int main(int argc, char **argv)
{
	const bool held = argc > 1 && !strcmp(argv[1], "held");
	if (!held && (argc < 2 || strcmp(argv[1], "free"))) {
		fprintf(stderr, "usage: handsource held|free [seconds]\n");
		return 3;
	}
	const double seconds = argc > 2 ? atof(argv[2]) : 20;
	alarm((unsigned)seconds + 60); // never left running

	const char *ext[] = {XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME, XR_EXT_HAND_TRACKING_EXTENSION_NAME, XR_EXT_HAND_TRACKING_DATA_SOURCE_EXTENSION_NAME};
	XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
	strcpy(ci.applicationInfo.applicationName, "handsource");
	ci.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
	ci.enabledExtensionCount = 3;
	ci.enabledExtensionNames = ext;
	XR(xrCreateInstance(&ci, &xi));
	XrSystemGetInfo sgi{XR_TYPE_SYSTEM_GET_INFO};
	sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
	XrSystemId sys;
	XR(xrGetSystem(xi, &sgi, &sys));
	XrGraphicsBindingVulkan2KHR g = Graphics(sys);
	XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
	sci.next = &g;
	sci.systemId = sys;
	XrSession s;
	XR(xrCreateSession(xi, &sci, &s));
	XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
	rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
	rs.poseInReferenceSpace.orientation.w = 1;
	XrSpace local;
	XR(xrCreateReferenceSpace(s, &rs, &local));

	// an action, as a game has: SteamVR reads the controllers for those who ask
	const char *const sides[2] = {"left", "right"};
	XrActionSetCreateInfo asc{XR_TYPE_ACTION_SET_CREATE_INFO};
	strcpy(asc.actionSetName, "main");
	strcpy(asc.localizedActionSetName, "main");
	XrActionSet set;
	XR(xrCreateActionSet(xi, &asc, &set));
	XrActionCreateInfo ac{XR_TYPE_ACTION_CREATE_INFO};
	strcpy(ac.actionName, "trigger");
	strcpy(ac.localizedActionName, "trigger");
	ac.actionType = XR_ACTION_TYPE_FLOAT_INPUT;
	XrAction trigger;
	XR(xrCreateAction(set, &ac, &trigger));
	const XrActionSuggestedBinding b[2] = {{trigger, Path("/user/hand/left/input/trigger/value")}, {trigger, Path("/user/hand/right/input/trigger/value")}};
	XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
	sb.interactionProfile = Path("/interaction_profiles/oculus/touch_controller");
	sb.countSuggestedBindings = 2;
	sb.suggestedBindings = b;
	XR(xrSuggestInteractionProfileBindings(xi, &sb));
	XrSessionActionSetsAttachInfo at{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
	at.countActionSets = 1;
	at.actionSets = &set;
	XR(xrAttachSessionActionSets(s, &at));

	auto create = Proc<PFN_xrCreateHandTrackerEXT>("xrCreateHandTrackerEXT");
	auto locate = Proc<PFN_xrLocateHandJointsEXT>("xrLocateHandJointsEXT");
	XrHandTrackingDataSourceEXT sources[2] = {XR_HAND_TRACKING_DATA_SOURCE_UNOBSTRUCTED_EXT, XR_HAND_TRACKING_DATA_SOURCE_CONTROLLER_EXT};
	XrHandTrackerEXT tracker[2][2]; // [hand][0: unobstructed alone, 1: any]
	for (int h = 0; h < 2; h++)
		for (int any = 0; any < 2; any++) {
			XrHandTrackingDataSourceInfoEXT src{XR_TYPE_HAND_TRACKING_DATA_SOURCE_INFO_EXT};
			src.requestedDataSourceCount = 1 + any;
			src.requestedDataSources = sources;
			XrHandTrackerCreateInfoEXT hc{XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT};
			hc.next = &src;
			hc.hand = h ? XR_HAND_RIGHT_EXT : XR_HAND_LEFT_EXT;
			hc.handJointSet = XR_HAND_JOINT_SET_DEFAULT_EXT;
			XR(create(s, &hc, &tracker[h][any]));
		}

	struct Seen
	{
		int frames, alone, free, controller; // `alone`: given to who asks for unobstructed hands alone
	} total[2] = {}, part[2] = {};
	bool running = false;
	const double started = Now();
	double from = 0, said = 0;
	while (Now() - started < seconds + 30 && !(from && Now() - from >= seconds)) {
		XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
		while (xrPollEvent(xi, &ev) == XR_SUCCESS) {
			if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
				const XrSessionState st = ((XrEventDataSessionStateChanged *)&ev)->state;
				if (st == XR_SESSION_STATE_READY) {
					XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
					bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
					XR(xrBeginSession(s, &bi));
					running = true;
				} else if (st == XR_SESSION_STATE_FOCUSED && !from) {
					from = said = Now();
					printf("handsource: focused, %.0f s of \"%s\"\n", seconds, argv[1]);
				} else if (st == XR_SESSION_STATE_STOPPING || st == XR_SESSION_STATE_EXITING || st == XR_SESSION_STATE_LOSS_PENDING) {
					fprintf(stderr, "handsource: SteamVR ended the session\n");
					return 3;
				}
			}
			ev = {XR_TYPE_EVENT_DATA_BUFFER};
		}
		if (!running) {
			usleep(10000);
			continue;
		}
		XrFrameState fs{XR_TYPE_FRAME_STATE};
		XR(xrWaitFrame(s, nullptr, &fs));
		XR(xrBeginFrame(s, nullptr));
		const XrActiveActionSet active{set, XR_NULL_PATH};
		XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
		sync.countActiveActionSets = 1;
		sync.activeActionSets = &active;
		XR(xrSyncActions(s, &sync));
		for (int h = 0; from && h < 2; h++) {
			bool on[2];
			XrHandTrackingDataSourceEXT is = XR_HAND_TRACKING_DATA_SOURCE_MAX_ENUM_EXT;
			for (int any = 0; any < 2; any++) {
				XrHandJointLocationEXT joints[XR_HAND_JOINT_COUNT_EXT];
				XrHandTrackingDataSourceStateEXT state{XR_TYPE_HAND_TRACKING_DATA_SOURCE_STATE_EXT};
				XrHandJointLocationsEXT out{XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
				out.next = &state;
				out.jointCount = XR_HAND_JOINT_COUNT_EXT;
				out.jointLocations = joints;
				XrHandJointsLocateInfoEXT li{XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
				li.baseSpace = local;
				li.time = fs.predictedDisplayTime;
				XR(locate(tracker[h][any], &li, &out));
				on[any] = out.isActive;
				if (any && state.isActive)
					is = state.dataSource;
			}
			for (Seen *c : {&total[h], &part[h]}) {
				c->frames++;
				c->alone += on[0];
				c->free += on[1] && is == XR_HAND_TRACKING_DATA_SOURCE_UNOBSTRUCTED_EXT;
				c->controller += on[1] && is == XR_HAND_TRACKING_DATA_SOURCE_CONTROLLER_EXT;
			}
		}
		XrFrameEndInfo fe{XR_TYPE_FRAME_END_INFO};
		fe.displayTime = fs.predictedDisplayTime;
		fe.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
		XR(xrEndFrame(s, &fe));
		if (from && Now() - said >= 1) {
			said = Now();
			for (int h = 0; h < 2; h++) {
				printf("%4.0f s %-5s of %3d frames: unobstructed alone %3d; any: unobstructed %3d, controller %3d\n", said - from, sides[h], part[h].frames,
				       part[h].alone, part[h].free, part[h].controller);
				part[h] = {};
			}
			fflush(stdout);
		}
	}

	int code = 0;
	for (int h = 0; h < 2; h++) {
		const Seen &t = total[h];
		const bool given = t.alone || t.free, wrong = held ? given : !t.alone;
		const int c = !given && !t.controller ? 2 : wrong ? 1 : 0;
		printf("%s hand, %s: %s (of %d frames: unobstructed alone %d; any: unobstructed %d, controller %d)\n", sides[h], argv[1],
		       c == 2 ? "NOTHING SEEN" : c ? "FAIL" : "PASS", t.frames, t.alone, t.free, t.controller);
		code = c == 1 || code == 1 ? 1 : c > code ? c : code;
	}
	xrDestroyInstance(xi);
	return code;
}
