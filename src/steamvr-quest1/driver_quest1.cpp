// driver_quest1: SteamVR HMD driver for the Oculus Quest 1 running SteamOS natively.
//
// The headset is already driven by Monado (IMU fusion, lens distortion, panel scan-out, proximity
// sensor). This driver is an OpenXR client of Monado:
//   - poses: xrLocateSpace(VIEW in LOCAL) -> TrackedDevicePoseUpdated, at each frame vrcompositor presents (250 Hz
//     before); Steam Link VR's own pose, with velocities, at 250 Hz (quest1_hmd_pose.h)
//   - frames: the HMD declares an identity distortion, so vrcompositor composites every layer into
//     an undistorted side-by-side image. vrcompositor always presents through a direct-mode
//     display, which the compat Vulkan layer simulates (src/vklayer-steamvr/quest1_display.c): its
//     swapchain images reach this driver over a unix socket as OPAQUE_FD memory, are imported into
//     the driver's Vulkan device, each half is blitted into an OpenXR swapchain and submitted as a
//     projection layer; Monado then distorts and scans out.
//     QUEST1_VIRTUAL_DISPLAY=1 uses IVRVirtualDisplay instead (backbuffer through
//     IVRIPCResourceManagerClient); vrcompositor 2.17 still needs a working direct-mode window then.
//   - pacing: a frame thread runs xrWaitFrame; its wake-ups are the "vsyncs" that
//     GetTimeSinceLastVsync reports, and WaitForPresent returns once a frame was handed to Monado.
//
// Runs inside vrserver, which must be started with the xr-run environment (Adreno Vulkan through
// libhybris: LD_LIBRARY_PATH=/opt/hybris/lib, LD_PRELOAD=libbionictls.so, XDG_RUNTIME_DIR=/run/monado).
// OpenXR and Vulkan are loaded with dlopen, so building needs headers only.
//
// Environment knobs while the hand-off is being verified on the device (docs/steamvr-port.md §8.5):
//   QUEST1_VD_FORMAT   VkFormat of the backbuffer (default 43 = R8G8B8A8_SRGB)
//   QUEST1_VD_WAITIDLE 1 = wait for the device to be idle before reading the backbuffer

#include <openvr_driver.h>

#include <vulkan/vulkan.h>
#define XR_USE_GRAPHICS_API_VULKAN
#define XR_USE_TIMESPEC
#include <time.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <dlfcn.h>
#include <pthread.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "../vklayer-steamvr/quest1_display_proto.h"
#include "../vklayer-steamvr/quest1_logcap.h"
#include "../vklayer-steamvr/quest1_rate_lock.h"
#include "../monado/src/xrt/compositor/main/quest1_direct_proto.h"
#include "../monado/src/xrt/compositor/main/quest1_lens_decenter.h"
#include "../monado/src/xrt/compositor/main/quest1_pose_age.h"
#include "battery.h"
#include "camera.h"
#include "chaperone_frame.h"
#include "quest1_ctrl_pose.h"
#include "quest1_head_ahead.h"
#include "quest1_hmd_pose.h"
#include "quest1_lens_model.h"
#include "controllers.h"
#include "menus_seen.h"
#include "../memguard/q1_menuhold.h"
#include "quest_game.h"
#include "rate_choice.h"
#include "wmr.h"

#include <atomic>
#include <chrono>
#include <cerrno>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace vr;

static void Log(const char *fmt, ...)
{
	char buf[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	VRDriverLog()->Log(buf);
}

//! The calling thread SCHED_RR 50 (vrserver has CAP_SYS_NICE): the threads on the frame's path (each present taken
//! and the next frame's pose published, the OpenXR frame loop) work well under 1 ms a frame but ran as normal threads:
//! under Steam's load (load average ~10) they woke late and vrcompositor's frames came late to Monado's warp, which then
//! showed the previous frame again (2026-11-09). 50 is the layer's cap for SteamVR's real-time threads (Q1_RT_MAX):
//! below Monado's vsync thread and the MDP's display thread.
static void Realtime(const char *who)
{
	sched_param sp{};
	sp.sched_priority = 50;
	int e = pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
	Log("quest1: %s thread SCHED_RR 50: %s\n", who, e ? strerror(e) : "ok");
}

//! The dashboard's state for q1-memguard (src/memguard/q1_webtrim.h): the file exists while the dashboard is hidden,
//! and Steam's and SteamVR's web UIs, which nobody sees then, are compressed into zram first (2026-12-21). Removed when
//! the dashboard opens and when the driver starts or stops, so that a stale file never limits a dashboard on screen.
static const char kDashboardHidden[] = "/run/user/1000/quest1-dashboard-hidden";

static void DashboardHidden(bool hidden)
{
	if (!hidden) {
		unlink(kDashboardHidden);
		return;
	}
	const int fd = open(kDashboardHidden, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	if (fd >= 0)
		close(fd);
}

static double MonotonicSeconds()
{
	timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

//! Monado's page (struct q1d_vsync), null until there is one
static const q1d_vsync *VsyncPage()
{
	static std::atomic<const q1d_vsync *> page{nullptr};
	static std::atomic<double> tried{0.0};
	const q1d_vsync *pg = page.load();
	if (!pg) {
		double t = MonotonicSeconds();
		if (tried.load() != 0.0 && t - tried.load() < 1.0)
			return nullptr;
		tried = t;
		int fd = open(Q1D_VSYNC_FILE, O_RDONLY | O_CLOEXEC);
		if (fd < 0)
			return nullptr;
		struct stat st;
		void *m = MAP_FAILED;
		if (fstat(fd, &st) == 0 && st.st_size >= (off_t)sizeof(q1d_vsync)) // smaller: SIGBUS on read
			m = mmap(nullptr, sizeof(q1d_vsync), PROT_READ, MAP_SHARED, fd, 0);
		close(fd);
		if (m == MAP_FAILED)
			return nullptr;
		const q1d_vsync *expected = nullptr;
		if (!page.compare_exchange_strong(expected, (const q1d_vsync *)m))
			munmap(m, sizeof(q1d_vsync));
		pg = page.load();
	}
	return pg;
}

//! The panels' real vsync from Monado's page (struct q1d_vsync): the last one (CLOCK_MONOTONIC ns), the period and the
//! count. vrcompositor times its frames on GetTimeSinceLastVsync and Prop_DisplayFrequency_Float: with the OpenXR frame
//! loop's wake-ups and 72 Hz it presented every 13.45 ms against the panels' 13.92 (71.82 Hz), its frames slid across
//! Monado's tick and came two in a period, then none (2026-11-09). `fresh`: only a vsync of the last 0.5 s (the panels
//! are on); otherwise the last one published, if any, for its period.
static bool RealVsync(int64_t *vsync, int64_t *period, uint64_t *count, bool fresh = true)
{
	const q1d_vsync *pg = VsyncPage();
	if (!pg)
		return false;
	for (int i = 0; i < 200; i++) {
		if (i >= 20) {
			timespec ts{0, 10000};
			nanosleep(&ts, nullptr);
		}
		uint32_t s0 = __atomic_load_n(&pg->seq, __ATOMIC_ACQUIRE);
		if (s0 & 1)
			continue;
		int64_t v = __atomic_load_n(&pg->vsync_ns, __ATOMIC_RELAXED);
		int64_t p = __atomic_load_n(&pg->period_ns, __ATOMIC_RELAXED);
		uint64_t c = __atomic_load_n(&pg->count, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&pg->seq, __ATOMIC_RELAXED) != s0)
			continue;
		if (v <= 0 || !q1d_period_ok(p) || (fresh && MonotonicSeconds() - v * 1e-9 > 0.5))
			return false;
		*vsync = v;
		*period = p;
		*count = c;
		return true;
	}
	return false;
}

//! What this driver and vrcompositor's layer say to each other while a Quest game runs (quest1_rate_lock.h), null: no page
static q1_rate_lock *RateLock()
{
	static q1_rate_lock *const l = q1_lock_map(Q1_LOCK_FILE);
	return l;
}

//! The panels' refresh rates (docs/direct-scanout.md, "90 Hz"): 72 Hz without Monado's page
struct PanelRate
{
	uint32_t hz = Q1D_HZ_BASE;              //!< the one they run at
	uint32_t rates[Q1D_RATES] = {Q1D_HZ_BASE}; //!< those they take, 72 first; 0: no more
	int64_t period = 0;                     //!< ns, measured
	//! What `rate` really is, in Hz
	float Hz(uint32_t rate) const { return q1d_rate_mhz(rate) / 1000.0f; }
	uint32_t Count() const
	{
		uint32_t n = 0;
		while (n < Q1D_RATES && rates[n])
			n++;
		return n;
	}
	bool Takes(uint32_t rate) const
	{
		for (uint32_t i = 0; i < Count(); i++)
			if (rates[i] == rate)
				return true;
		return false;
	}
	//! The rate that `hz` is meant to be, 0: none of them. SteamVR's settings hold it as somebody wrote it: 89.77, or 90
	uint32_t Meant(float hz) const
	{
		for (uint32_t i = 0; i < Count(); i++)
			if (fabsf(rates[i] - hz) < 1)
				return rates[i];
		return 0;
	}
};

static PanelRate ReadPanelRate()
{
	PanelRate r;
	if (const q1d_vsync *pg = VsyncPage()) {
		const uint32_t hz = __atomic_load_n(&pg->hz, __ATOMIC_RELAXED);
		r.hz = hz ? hz : Q1D_HZ_BASE;
		r.period = __atomic_load_n(&pg->period_ns, __ATOMIC_RELAXED);
		if (__atomic_load_n(&pg->rates[0], __ATOMIC_RELAXED) == Q1D_HZ_BASE) // (an older Monado: something else)
			for (int i = 1; i < Q1D_RATES; i++)
				r.rates[i] = __atomic_load_n(&pg->rates[i], __ATOMIC_RELAXED);
	}
	if (!q1d_period_ok(r.period))
		r.period = q1d_real_period_ns(r.hz);
	return r;
}

// --- dynamically loaded OpenXR and Vulkan ------------------------------------------------------

#define XR_FUNCS(X)                                                                                                    \
	X(xrDestroyInstance)                                                                                           \
	X(xrGetSystem)                                                                                                 \
	X(xrCreateSession)                                                                                             \
	X(xrDestroySession)                                                                                            \
	X(xrBeginSession)                                                                                              \
	X(xrEndSession)                                                                                                \
	X(xrRequestExitSession)                                                                                        \
	X(xrPollEvent)                                                                                                 \
	X(xrCreateReferenceSpace)                                                                                      \
	X(xrLocateSpace)                                                                                               \
	X(xrLocateViews)                                                                                               \
	X(xrEnumerateViewConfigurationViews)                                                                           \
	X(xrEnumerateSwapchainFormats)                                                                                 \
	X(xrCreateSwapchain)                                                                                           \
	X(xrDestroySwapchain)                                                                                          \
	X(xrEnumerateSwapchainImages)                                                                                  \
	X(xrAcquireSwapchainImage)                                                                                     \
	X(xrWaitSwapchainImage)                                                                                        \
	X(xrReleaseSwapchainImage)                                                                                     \
	X(xrWaitFrame)                                                                                                 \
	X(xrBeginFrame)                                                                                                \
	X(xrEndFrame)                                                                                                  \
	X(xrGetVulkanGraphicsRequirements2KHR)                                                                         \
	X(xrCreateVulkanInstanceKHR)                                                                                   \
	X(xrGetVulkanGraphicsDevice2KHR)                                                                               \
	X(xrCreateVulkanDeviceKHR)                                                                                     \
	X(xrConvertTimespecTimeToTimeKHR)

#define VK_FUNCS(X)                                                                                                    \
	X(vkGetPhysicalDeviceQueueFamilyProperties)                                                                    \
	X(vkGetPhysicalDeviceMemoryProperties)                                                                         \
	X(vkGetDeviceQueue)                                                                                            \
	X(vkDeviceWaitIdle)                                                                                            \
	X(vkCreateCommandPool)                                                                                         \
	X(vkAllocateCommandBuffers)                                                                                    \
	X(vkResetCommandBuffer)                                                                                        \
	X(vkBeginCommandBuffer)                                                                                        \
	X(vkEndCommandBuffer)                                                                                          \
	X(vkCmdPipelineBarrier)                                                                                        \
	X(vkCmdBlitImage)                                                                                              \
	X(vkQueueSubmit)                                                                                               \
	X(vkCreateFence)                                                                                               \
	X(vkWaitForFences)                                                                                             \
	X(vkResetFences)                                                                                               \
	X(vkCreateImage)                                                                                               \
	X(vkDestroyImage)                                                                                              \
	X(vkGetImageMemoryRequirements)                                                                                \
	X(vkAllocateMemory)                                                                                            \
	X(vkFreeMemory)                                                                                                \
	X(vkBindImageMemory)                                                                                           	X(vkCreateBuffer)                                                                                              	X(vkGetBufferMemoryRequirements)                                                                               	X(vkBindBufferMemory)                                                                                          	X(vkMapMemory)                                                                                                 	X(vkCmdCopyImageToBuffer)

#define DECLARE(name) static PFN_##name p##name;
XR_FUNCS(DECLARE)
VK_FUNCS(DECLARE)
static PFN_xrGetInstanceProcAddr pxrGetInstanceProcAddr;
static PFN_xrCreateInstance pxrCreateInstance;
static PFN_vkGetInstanceProcAddr pvkGetInstanceProcAddr;

static bool LoadLibraries()
{
	void *xr = dlopen("libopenxr_loader.so.1", RTLD_NOW | RTLD_LOCAL);
	void *vk = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
	if (!xr || !vk) {
		Log("quest1: dlopen failed: %s (run vrserver with the xr-run environment)\n", dlerror());
		return false;
	}
	pxrGetInstanceProcAddr = (PFN_xrGetInstanceProcAddr)dlsym(xr, "xrGetInstanceProcAddr");
	pvkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(vk, "vkGetInstanceProcAddr");
	if (!pxrGetInstanceProcAddr || !pvkGetInstanceProcAddr)
		return false;
	pxrGetInstanceProcAddr(XR_NULL_HANDLE, "xrCreateInstance", (PFN_xrVoidFunction *)&pxrCreateInstance);
	return pxrCreateInstance != nullptr;
}

#define XR_CHECK(call)                                                                                                 \
	do {                                                                                                           \
		XrResult r_ = (call);                                                                                  \
		if (XR_FAILED(r_)) {                                                                                   \
			Log("quest1: %s failed (%d)\n", #call, (int)r_);                                               \
			return false;                                                                                  \
		}                                                                                                      \
	} while (0)
#define VK_CHECK(call)                                                                                                 \
	do {                                                                                                           \
		VkResult r_ = (call);                                                                                  \
		if (r_ != VK_SUCCESS) {                                                                                \
			Log("quest1: %s failed (%d)\n", #call, (int)r_);                                               \
			return false;                                                                                  \
		}                                                                                                      \
	} while (0)

//! The IPD set with the Quest 1's slider, in mm, 0 if unknown. The slider moves each panel together
//! with its lens, so it only changes the eye separation, not the distortion. The slider is a
//! potentiometer on the PMIC's ADC; as Meta's IAD sensor HAL: voltage -> resistance (9.1 kOhm
//! divider from 3.3 V), interpolated between the factory points /persist/IPD_{MIN,MAX} (mV) and
//! /persist/IAD_{MIN,MAX} (mm), plus 54.6 mm. QUEST1_IPD_MM overrides it.
static float SliderIpdMm()
{
	if (const char *env = getenv("QUEST1_IPD_MM"))
		return (float)atof(env);
	static float rMin = -1, rMax, iadMin, iadMax;
	auto readf = [](const char *path, float *v) {
		FILE *f = fopen(path, "r");
		bool ok = f && fscanf(f, "%f", v) == 1;
		if (f)
			fclose(f);
		return ok;
	};
	auto ohms = [](float volts) { return volts * 9.1f / (3.3f - volts); };
	if (rMin < 0) {
		float mvMin, mvMax;
		if (!readf("/persist/IPD_MIN", &mvMin) || !readf("/persist/IPD_MAX", &mvMax) ||
		    !readf("/persist/IAD_MIN", &iadMin) || !readf("/persist/IAD_MAX", &iadMax) || mvMax <= mvMin) {
			rMin = 0, rMax = 0;
			return 0;
		}
		rMin = ohms(mvMin / 1000), rMax = ohms(mvMax / 1000);
	}
	if (rMax <= rMin)
		return 0;
	FILE *f = fopen("/sys/devices/soc/800f000.qcom,spmi/spmi-0/spmi0-00/"
	                "800f000.qcom,spmi:qcom,pm8998@0:vadc@3100/ipd_sensor", "r");
	long uv = 0;
	bool ok = f && fscanf(f, "Result:%ld", &uv) == 1;
	if (f)
		fclose(f);
	if (!ok)
		return 0;
	float r = std::min(std::max(ohms(uv * 1e-6f), rMin), rMax);
	return iadMin + (iadMax - iadMin) * (r - rMin) / (rMax - rMin) + 54.6f;
}

// p * (x, 0, 0): an eye position from the head pose and half the IPD
static XrPosef EyeFromHead(const XrPosef &head, float x)
{
	const XrQuaternionf &q = head.orientation;
	float rx = x * (1 - 2 * (q.y * q.y + q.z * q.z));
	float ry = x * (2 * (q.x * q.y + q.w * q.z));
	float rz = x * (2 * (q.x * q.z - q.w * q.y));
	XrPosef e = head;
	e.position = {head.position.x + rx, head.position.y + ry, head.position.z + rz};
	return e;
}

// --- OpenXR backend ----------------------------------------------------------------------------------

//! A vrcompositor backbuffer imported from its OPAQUE_FD memory.
struct Backbuffer
{
	VkImage image = VK_NULL_HANDLE;
	VkDeviceMemory memory = VK_NULL_HANDLE;
};

class XrBackend
{
public:
	bool Init();
	void Shutdown();
	//! what the Touch controllers need of the session (controllers.cpp)
	ControllerXr ControllerContext()
	{
		return {pxrGetInstanceProcAddr, instance, session, local, [this] { return Now(); }, headHeight};
	}

	// tracking: the pose only changes when vrcompositor presents a frame. At each present of
	// frame k, the display socket thread calls onPresent, which publishes a new pose (predicted, no
	// velocity, so SteamVR renders with exactly that pose) before vrcompositor resumes; frame k+1 is
	// therefore rendered with it, and the frame thread submits frame k+1 to Monado with that same
	// pose. Monado's reprojection then only corrects the latency, not a render/submit mismatch.
	// A velocity would not do (2026-11-12): vrcompositor then renders for a time of its own, which is ~39 ms after
	// the pose came, but ~7 ms later for seconds at a time, so frames would be off by velocity x 7 ms. Steam Link VR,
	// which needs one, gets another pose (LocateNow, quest1_hmd_pose.h).
	bool LocateAhead(DriverPose_t &pose, XrPosef *xrPose);
	//! The head's pose now, with its velocities, for vrlink (quest1_hmd_pose.h); seq, publish_ns and reader_ns untouched
	bool LocateNow(q1_hmd_pose &out);
	//! The head's pose in SteamVR's raw space (as the HMD pose: floor and anchor applied) at a CLOCK_MONOTONIC time
	bool LocateRawAt(int64_t monoNs, HmdMatrix34_t &raw);
	void ApplyNeckModel(XrSpaceLocation &loc);
	void HoldPosition(XrSpaceLocation &loc);
	std::mutex holdMutex;
	XrVector3f lastTrackedPos = {};
	bool haveTrackedPos = false;
	int64_t lastWhenNs = 0; //!< CLOCK_MONOTONIC time of the last LocateAhead's prediction (same thread as its caller)
	std::atomic<int64_t> lastAheadNs{0}; //!< and when that was
	bool aheadValid = false;             //!< and how the head moved then (quest1_head_ahead.h)
	float aheadVel[3] = {}, aheadAng[3] = {};
	void RecordFramePose(uint64_t frame, const XrPosef &pose);
	//! Set by the HMD's Activate/Deactivate (vrserver's thread), called by the display socket thread: under its mutex,
	//! called on a copy outside it (2026-12-12 review: unguarded, Deactivate could destroy it mid-call: vrserver
	//! crashed as SteamVR stopped with vrcompositor still presenting).
	void SetOnPresent(std::function<void(uint64_t)> f)
	{
		std::lock_guard<std::mutex> l(onPresentMutex);
		onPresent = std::move(f);
	}
	void CallOnPresent(uint64_t frame)
	{
		std::function<void(uint64_t)> f;
		{
			std::lock_guard<std::mutex> l(onPresentMutex);
			f = onPresent;
		}
		if (f)
			f(frame);
	}
	std::mutex onPresentMutex;
	std::function<void(uint64_t presentedFrame)> onPresent;
	std::atomic<double> lastPresent{0}; //!< MonotonicSeconds of the last display present
	float headHeight = 1.65f;    //!< a 3DoF head sits at this height above SteamVR's floor
	//! pose publication -> photons through vrcompositor, the layer and Monado: adjusted to what Monado measures
	//! (ReadPoseAge), unless fixed by QUEST1_POSE_PREDICT_MS or /tmp/quest1-pose-mode
	std::atomic<uint64_t> predictNs{50000000};
	std::atomic<uint64_t> predictToNs{50000000}; //!< where it glides to (LocateAhead)
	std::atomic<bool> predictFixed{false};
	//! debug, from /tmp/quest1-pose-mode: 0 submit the render pose, 1 submit the display-time pose
	std::atomic<int> submitMode{0};
	//! 3DoF neck model: the eyes turn about the neck, NeckToEye above and in front of it
	std::atomic<bool> neckModel{true};
	XrFovf fov[2] = {};
	float ipd = 0.063f;
	uint32_t eyeWidth = 0, eyeHeight = 0;
	//! vrcompositor's output (the simulated display), both eyes side by side. Its distortion pass
	//! fills it every frame, so a smaller one costs much less GPU (2448x1360 -> 1224x680: 40 ->
	//! 60 fps); the blit to Monado's swapchains scales it back. QUEST1_DISPLAY_SIZE=WxH, also read
	//! by the simulated display in the compat layer: both must agree.
	uint32_t OutputWidth() const { return outputWidth ? outputWidth : eyeWidth * 2; }
	uint32_t OutputHeight() const { return outputHeight ? outputHeight : eyeHeight; }
	uint32_t outputWidth = 0, outputHeight = 0;
	//! QUEST1_DIRECT_SCANOUT=1: vrcompositor distorts for the lenses itself and the Vulkan layer puts
	//! its 2880x1600 output straight on the panels (quest1_scanout.c); Monado only tracks.
	bool directScanout = false;
	// debug (QUEST1_POSE_TAG=1): frames are posed alternately straight ahead / looking down, and
	// three rows of each displayed frame are read back, to see which pose a frame was rendered with
	bool poseTag = false;
	static float PoseTagPitch(uint64_t frame)
	{
		static const float deg[5] = {0, 30, -30, 40, -40};
		return deg[frame % 5] / 57.2958f;
	}

	// virtual display
	void Present(SharedTextureHandle_t backbuffer);
	void WaitForPresent();
	bool TimeSinceLastVsync(float *seconds, uint64_t *counter);
	bool useVirtualDisplay = false;

private:
	bool InitVulkan();
	bool InitSession();
	bool CreateSwapchains();
	//! The swapchains are made at the first frame that goes through this driver: with direct scanout
	//! (vrcompositor's frames go to Monado's socket, quest1_direct_proto.h) none does, and their 2 x 3
	//! images (6.6 MB of ION each, in Monado) would sit unused.
	bool EnsureSwapchains()
	{
		if (swapchain[1] || swapchainsTried)
			return swapchain[1] != XR_NULL_HANDLE;
		swapchainsTried = true;
		return CreateSwapchains();
	}
	bool swapchainsTried = false;
	Backbuffer *Import(SharedTextureHandle_t handle);
	bool BlitHalves(const Backbuffer &bb, uint32_t srcWidth, uint32_t srcHeight, VkImageLayout srcLayout,
	                const uint32_t index[2]);
	// simulated display (quest1_display.c in vrcompositor)
	void DisplayThread();
	void ImportDisplay();
	void ReleaseDisplayImage(int index);
	void FrameThread();
	XrTime Now();

	XrInstance instance = XR_NULL_HANDLE;
	XrSystemId system = XR_NULL_SYSTEM_ID;
	XrSession session = XR_NULL_HANDLE;
	XrSpace local = XR_NULL_HANDLE, view = XR_NULL_HANDLE;
	XrSwapchain swapchain[2] = {};
	std::vector<XrSwapchainImageVulkan2KHR> images[2];
	VkFormat backbufferFormat = VK_FORMAT_R8G8B8A8_SRGB;
	bool waitIdle = false;
	VkBuffer probeBuf = VK_NULL_HANDLE;
	VkDeviceMemory probeMem = VK_NULL_HANDLE;
	uint8_t *probeMap = nullptr;
	uint32_t probeWidth = 0;
	bool probed = false;
	bool CreateProbe(uint32_t width);
	// debug: touch /tmp/quest1-snap and the next displayed frame lands in /tmp/quest1-snap.ppm
	VkBuffer snapBuf = VK_NULL_HANDLE;
	VkDeviceMemory snapMem = VK_NULL_HANDLE;
	uint8_t *snapMap = nullptr;
	uint32_t snapW = 0, snapH = 0;
	bool snapped = false;
	bool CreateHostBuffer(VkDeviceSize size, VkBuffer *buf, VkDeviceMemory *mem, uint8_t **map);
	void WriteSnapshot(VkFormat format);

	VkInstance vkInstance = VK_NULL_HANDLE;
	VkPhysicalDevice phys = VK_NULL_HANDLE;
	VkDevice device = VK_NULL_HANDLE;
	uint32_t queueFamily = 0;
	VkQueue queue = VK_NULL_HANDLE;
	VkCommandPool pool = VK_NULL_HANDLE;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;

	std::map<SharedTextureHandle_t, Backbuffer> backbuffers; //!< Only touched by the frame thread.

	// hand-off between Present() (vrserver's virtual display thread) and the frame thread
	std::mutex frameMutex;
	std::condition_variable frameCond;
	SharedTextureHandle_t pending = 0;
	uint64_t presentCount = 0, consumedCount = 0;
	double lastVsync = 0;
	uint64_t vsyncCount = 0;

	std::thread frameThread;
	std::atomic<bool> running{false};
	bool sessionRunning = false;

	// simulated display: the socket thread fills these under frameMutex, the frame thread imports
	std::thread displayThread;
	int listenFd = -1, clientFd = -1;
	qd_msg displayDesc{};
	int displayFds[QD_MAX_IMAGES] = {-1, -1, -1, -1};
	bool displayChanged = false;
	int presentedIndex = -1;
	uint64_t presentedFrame = 0;

	// the pose each display frame was rendered with (RecordFramePose), looked up by the frame thread
	struct PoseSample
	{
		uint64_t frame = 0;
		XrPosef pose{};
		int64_t whenNs = 0;
	};
	std::mutex poseRingMutex;
	PoseSample poseRing[64];
	bool PoseForFrame(uint64_t frame, XrPosef *pose, int64_t *whenNs = nullptr);
	void FillPosed(qd_msg &ack);
	// frame thread only
	Backbuffer displayImages[QD_MAX_IMAGES];
	uint32_t displayCount = 0, displayWidth = 0, displayHeight = 0;
};

#include "driver_quest1_backend.cpp"
#include "driver_quest1_display.cpp"
#include "driver_quest1_hmd.cpp"

class Quest1Provider : public IServerTrackedDeviceProvider
{
public:
	EVRInitError Init(IVRDriverContext *ctx) override
	{
		VR_INIT_SERVER_DRIVER_CONTEXT(ctx);
		if (!xr.Init()) {
			Log("quest1: cannot reach Monado through OpenXR, no headset\n");
			xr.Shutdown();
			return VRInitError_Driver_Failed;
		}
		SelectDashboardBindings();
		hmd = new Quest1Hmd(xr);
		if (!VRServerDriverHost()->TrackedDeviceAdded("QUEST1-SteamOS", TrackedDeviceClass_HMD, hmd)) {
			// the frame and display threads xr.Init started go first: vrserver may unload the driver after a failed
			// Init, and they would run on in unmapped code (2026-12-12 review)
			Log("quest1: the headset could not be added\n");
			xr.Shutdown();
			delete hmd;
			hmd = nullptr;
			return VRInitError_Driver_Failed;
		}
		seen = {};
		DashboardHidden(false);
		controllers.Init(xr.ControllerContext());
		wmr.Init(); // Windows Mixed Reality controllers, when q1wmrd has any (wmr.cpp)
		return VRInitError_None;
	}
	void Cleanup() override
	{
		DashboardHidden(false);
		Quest1BatteryShutdown();
		wmr.Shutdown();
		controllers.Shutdown();
		xr.Shutdown();
		delete hmd;
		hmd = nullptr;
		VR_CLEANUP_SERVER_DRIVER_CONTEXT();
	}
	const char *const *GetInterfaceVersions() override { return k_InterfaceVersions; }
	void RunFrame() override
	{
		VREvent_t e;
		while (VRServerDriverHost()->PollNextEvent(&e, sizeof(e))) {
			if (e.eventType == VREvent_KeyboardOpened_Global)
				menuhold_wake(); // (a game's: its page may stand still beside it)
			if (seen.OnEvent(e.eventType))
				DashboardHidden(!seen.Any());
			if (e.eventType == VREvent_DashboardActivated || e.eventType == VREvent_DashboardDeactivated)
				Quest1FrameDashboard(e.eventType == VREvent_DashboardActivated);
			if (e.eventType == VREvent_ChaperoneRoomSetupStarting || e.eventType == VREvent_ChaperoneRoomSetupCommitted)
				Quest1FrameRoomSetup(e.eventType == VREvent_ChaperoneRoomSetupCommitted);
			controllers.OnEvent(e);
			wmr.OnEvent(e);
		}
		controllers.PollRequests();
		PollSettingsActions();
	}
	bool ShouldBlockStandbyMode() override { return false; }
	void EnterStandby() override {}
	void LeaveStandby() override {}

private:
	MenusSeen seen;
	static_assert(MenusSeen::DashboardActivated == VREvent_DashboardActivated && MenusSeen::DashboardDeactivated == VREvent_DashboardDeactivated &&
	              MenusSeen::KeyboardOpened == VREvent_KeyboardOpened_Global && MenusSeen::KeyboardClosed == VREvent_KeyboardClosed_Global);

	//! The "Oculus Quest" page of SteamVR's settings (resources/settings/quest1_settingsschema.json, merged into
	//! SteamVR's schema by steamvr-q1). The schema has no button control: an action is a toggle the driver turns back
	//! off once it has acted. Checked twice a second.
	void PollSettingsActions()
	{
		const auto now = std::chrono::steady_clock::now();
		if (now < nextSettingsPoll)
			return;
		nextSettingsPoll = now + std::chrono::milliseconds(500);
		EVRSettingsError err = VRSettingsError_None;
		// the panels' brightness for Monado (comp_window_mdp.c MDP_BRIGHTNESS_FILE), in percent of the backlight,
		// from SteamVR's own display brightness (steamvr/analogGain, a linear gain: the dashboard's slider and
		// Steam's quick menu set it, Prop_DisplaySupportsAnalogGain_Bool shows them)
		SettingToFile("steamvr", "analogGain", 100.0f, 2.0f, 100.0f, "/tmp/quest1-brightness", writtenBrightness,
		              "display brightness %.0f %% (backlight)");
		// Meta's hand tracking: q1handsd follows /tmp/quest1-hands ("auto" or "off"; docs/hand-tracking.md)
		ToggleToFile("handTracking", "/tmp/quest1-hands", "auto\n", writtenHands, "hand tracking");
		// black shown as the lowest level the panels keep lit: Monado's warp follows /tmp/quest1-black-lift ("on" or
		// "off"; quest1_black_lift.h, docs/direct-scanout.md)
		ToggleToFile("reduceBlackSmear", "/tmp/quest1-black-lift", "on\n", writtenBlackLift, "black smearing reduced:");
		// the room view from the pictures taken for the controllers' LEDs (src/camtap/roomview_dark.h)
		ToggleToFile("passthroughDark", "/tmp/quest1-passthrough-dark", "on\n", writtenDark, "dark passthrough");
		{ // the cameras' mains frequency: q1-mains (device/q1-mains.py) follows /tmp/quest1-mains ("auto", "50", "60")
			int hz = MainsSetting();
			if (hz != writtenMains) {
				if (FILE *f = fopen("/tmp/quest1-mains.tmp", "w")) {
					if (hz)
						fprintf(f, "%d\n", hz);
					else
						fputs("auto\n", f);
					fclose(f);
					chmod("/tmp/quest1-mains.tmp", 0644);
					rename("/tmp/quest1-mains.tmp", "/tmp/quest1-mains");
					writtenMains = hz;
					Log("quest1: settings: mains frequency %s\n", hz == 50 ? "50 Hz" : hz == 60 ? "60 Hz" : "auto");
				}
			}
		}
		PollLogsSetting();
		if (hmd)
			hmd->PollRate();
		err = VRSettingsError_None;
		if (!VRSettings()->GetBool("driver_quest1", "clearSpatialAnchors", &err) || err != VRSettingsError_None)
			return;
		// q1anchord (root, the tracking stack) removes the trigger and forgets every map (docs/boundary.md)
		if (FILE *f = fopen("/tmp/quest1-clear-map", "w"))
			fclose(f);
		Log("quest1: settings: clearing the spatial anchor map\n");
		VRSettings()->SetBool("driver_quest1", "clearSpatialAnchors", false, &err);
	}

	//! driver_quest1/logs, our logs on or off (issue #116). The system's setting, /etc/quest1/log.conf (set by the
	//! install, changed by `quest1-log`), is what the page shows: read at each poll, shown again when it changed. A
	//! change made on the page goes to /tmp/quest1-logs, which q1-log.path hands to `quest1-log follow` (root).
	void PollLogsSetting()
	{
		EVRSettingsError err = VRSettingsError_None;
		const int system = q1_log_enabled(Q1_LOG_CONF);
		if (system != systemLogs) {
			systemLogs = shownLogs = system;
			VRSettings()->SetBool("driver_quest1", "logs", system, &err);
			return;
		}
		const bool on = VRSettings()->GetBool("driver_quest1", "logs", &err);
		if (err != VRSettingsError_None || (int)on == shownLogs)
			return;
		if (FILE *f = fopen("/tmp/quest1-logs.tmp", "w")) {
			fputs(on ? "on\n" : "off\n", f);
			fclose(f);
			chmod("/tmp/quest1-logs.tmp", 0644);
			rename("/tmp/quest1-logs.tmp", "/tmp/quest1-logs");
			shownLogs = on;
			Log("quest1: settings: logs %s\n", on ? "on" : "off");
		}
	}

	//! A driver_quest1 toggle for another process: `on` or "off" written to `path` (atomically) when it changes. A toggle
	//! that cannot be read is off.
	void ToggleToFile(const char *key, const char *path, const char *on, int &written, const char *what)
	{
		EVRSettingsError err = VRSettingsError_None;
		const bool v = VRSettings()->GetBool("driver_quest1", key, &err) && err == VRSettingsError_None;
		if ((int)v == written)
			return;
		const std::string tmp = std::string(path) + ".tmp";
		FILE *f = fopen(tmp.c_str(), "w");
		if (!f)
			return;
		fputs(v ? on : "off\n", f);
		fclose(f);
		chmod(tmp.c_str(), 0644);
		if (rename(tmp.c_str(), path) != 0)
			return;
		written = v;
		Log("quest1: settings: %s %s\n", what, v ? "on" : "off");
	}

	//! A float setting for another process: written to `path` (atomically) when it changes.
	//! (The value times `scale`, clamped to [lo, hi]: SteamVR's default analogGain is 1.3, our maximum 1.)
	void SettingToFile(const char *section, const char *key, float scale, float lo, float hi, const char *path,
	                   float &written, const char *what)
	{
		EVRSettingsError err = VRSettingsError_None;
		float v = VRSettings()->GetFloat(section, key, &err) * scale;
		v = roundf(std::min(std::max(v, lo), hi) * 10.0f) / 10.0f;
		if (err != VRSettingsError_None || v == written)
			return;
		std::string tmp = std::string(path) + ".tmp";
		FILE *f = fopen(tmp.c_str(), "w");
		if (!f)
			return;
		fprintf(f, "%.1f\n", v);
		fclose(f);
		if (rename(tmp.c_str(), path) != 0)
			return;
		written = v;
		char msg[128];
		snprintf(msg, sizeof(msg), what, v);
		Log("quest1: settings: %s\n", msg);
	}

	//! driver_quest1/mainsFrequency: 0 (auto, from the time zone), 50 or 60. The settings page's select may store the
	//! option as a string: both are read. Anything else is auto.
	static int MainsSetting()
	{
		EVRSettingsError err = VRSettingsError_None;
		int hz = VRSettings()->GetInt32("driver_quest1", "mainsFrequency", &err);
		if (err != VRSettingsError_None) {
			char s[16] = "";
			err = VRSettingsError_None;
			VRSettings()->GetString("driver_quest1", "mainsFrequency", s, sizeof(s), &err);
			hz = err == VRSettingsError_None ? atoi(s) : 0;
		}
		return hz == 50 || hz == 60 ? hz : 0;
	}

	//! SteamVR takes the oculus_touch controller type's dashboard bindings from its own Oculus driver, so the
	//! default_bindings of our input profile are never used: no right Oculus button, no double click for the
	//! camera view, none of the Frame's grip actions. Steam Link VR (vrlink.client) gets vrlink's own Knuckles
	//! binding the same way, whose legacy layout is not the Frame's one vrlink reads (no buttons for the PC, see
	//! src/v4l2shim/quest1_vrlink.c). Select ours as the bindings UI would (it saves these keys), unless the user
	//! picked another.
	static void SelectDashboardBindings()
	{
		Dl_info info{};
		if (!dladdr((void *)&SelectDashboardBindings, &info) || !info.dli_fname)
			return;
		std::string root = info.dli_fname; // <root>/bin/linuxarm64/driver_quest1.so
		for (int up = 0; up < 3; up++) {
			size_t slash = root.rfind('/');
			if (slash == std::string::npos)
				return;
			root.resize(slash);
		}
		static const struct {
			const char *app, *key, *file, *theirs; // theirs: a choice of SteamVR's own we replace
		} apps[] = {
		    // the key ends with the binding's category: steamvrinput for an app with actions, legacy for one without
		    {"openvr.component.vrcompositor", "oculus_touch_250820_CurrentURL_steamvrinput",
		     "quest1_touch_vrcompositor_bindings.json", "/drivers/oculus/"},
		    {"vrlink.client", "oculus_touch_250820_CurrentURL_legacy", "quest1_touch_vrlink_bindings.json", "/tools/vrlink/"},
		    // (nothing bound: a binding that is there keeps SteamVR's bindings page from being opened, hidden, 240 MB)
		    {"steam.client", "oculus_touch_250820_CurrentURL_steamvrinput", "quest1_touch_steam_bindings.json", "/drivers/oculus/"},
		};
		for (const auto &a : apps) {
			const std::string url = "file://" + root + "/resources/input/" + a.file;
			char cur[1024] = "";
			EVRSettingsError err = VRSettingsError_None;
			VRSettings()->GetString(a.app, a.key, cur, sizeof(cur), &err);
			if (url == cur || (cur[0] && !strstr(cur, a.theirs)))
				continue;
			VRSettings()->SetString(a.app, a.key, url.c_str(), &err);
			Log("quest1: %s bindings: %s (%d)\n", a.app, url.c_str(), (int)err);
		}
	}

	XrBackend xr;
	Quest1Hmd *hmd = nullptr;
	Quest1Controllers controllers;
	Quest1Wmr wmr;
	std::chrono::steady_clock::time_point nextSettingsPoll{};
	float writtenBrightness = -1.0f;
	int writtenHands = -1;
	int writtenBlackLift = -1;
	int writtenDark = -1;
	int writtenMains = -1;
	int systemLogs = -1, shownLogs = -1; // /etc/quest1/log.conf's state as last read; the page's as last seen
};

static Quest1Provider g_provider;

extern "C" __attribute__((visibility("default"))) void *HmdDriverFactory(const char *name, int *ret)
{
	if (!strcmp(name, IServerTrackedDeviceProvider_Version))
		return &g_provider;
	if (ret)
		*ret = VRInitError_Init_InterfaceNotFound;
	return nullptr;
}
