// scenewatch SECONDS [show]: what vrcompositor makes of the VR application that runs, a line a second (issue #94, docs/lepton-prep.md,
// "Why a slow application is not seen"). Test tool, for the headset:
//   aarch64-linux-gnu-g++ -std=c++17 -O2 -Wall -I/root/openvr-sdk/headers -o scenewatch scenewatch.cpp
//     -L/root/openvr-sdk/lib/linuxarm64 -lopenvr_api -Wl,-rpath,/opt/steamvr/bin/linuxarm64
//
// grid: how much of SteamVR's grid (its waiting scene) covers the application, 1 all of it, 0 none.
// shown N times: how many of the application's frames stayed on the panels for 1, 2, 3... of their periods. vrcompositor uncovers a new
//   application once two frames of it came in two periods running, so not one whose frames all stay for 2 and more.
// show: the message that an application's own IVRCompositor::FadeGrid(0.2, false) sends, once, at the start: uncovered whatever its speed.
#include <openvr.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

using namespace vr;

// not in the public SDK: as in src/camtap/vrmailbox.cpp
struct Mailbox
{
	virtual int Register(const char *name, uint64_t *handle) = 0;
	virtual int Unregister(uint64_t handle) = 0;
	virtual int Send(uint64_t handle, const char *to, const char *message) = 0;
	virtual int Read(uint64_t handle, char *buffer, uint32_t size, uint32_t *bytes) = 0;
};

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	const int seconds = argc > 1 ? atoi(argv[1]) : 10;
	EVRInitError e = VRInitError_None;
	VR_Init(&e, VRApplication_Background);
	if (e != VRInitError_None) {
		printf("scenewatch: VR_Init: %s\n", VR_GetVRInitErrorAsEnglishDescription(e));
		return 1;
	}
	uint32_t app = VRCompositor()->GetCurrentSceneFocusProcess();
	if (argc > 2 && !strcmp(argv[2], "show")) {
		char m[160];
		snprintf(m, sizeof(m), "{\"type\":\"fade_grid\",\"pid\":%u,\"seconds\":0.2,\"fade_grid_in\":false}", app);
		uint64_t h = 0;
		Mailbox *mb = (Mailbox *)VR_GetGenericInterface("IVRMailbox_001", &e);
		int a = mb ? mb->Register("q1_scenewatch", &h) : -1, b = a ? -1 : mb->Send(h, "vrcompositor_systemlayer", m);
		printf("uncover application %u: %d %d\n", app, a, b);
		usleep(200000);
		if (!a)
			mb->Unregister(h);
	}
	static Compositor_FrameTiming f[128];
	uint32_t last = 0;
	for (int s = 0; s < seconds; s++) {
		float low = 9, high = -9;
		for (int i = 0; i < 20; i++) {
			float g = VRCompositor()->GetCurrentGridAlpha();
			low = g < low ? g : low, high = g > high ? g : high;
			usleep(50000);
		}
		memset(f, 0, sizeof(f));
		f[0].m_nSize = sizeof(f[0]);
		uint32_t n = VRCompositor()->GetFrameTimings(f, 128), frames = 0, times[6] = {}, dropped = 0;
		double gpu = 0, all = 0, own = 0, every = 0;
		for (uint32_t i = 0; i < n; i++) {
			if (last && (int32_t)(f[i].m_nFrameIndex - last) <= 0)
				continue;
			frames++, dropped += f[i].m_nNumDroppedFrames;
			times[f[i].m_nNumFramePresents < 5 ? f[i].m_nNumFramePresents : 5]++;
			gpu += f[i].m_flPreSubmitGpuMs + f[i].m_flPostSubmitGpuMs, own += f[i].m_flCompositorRenderGpuMs;
			all += f[i].m_flTotalRenderGpuMs, every += f[i].m_flClientFrameIntervalMs;
		}
		if (n)
			last = f[n - 1].m_nFrameIndex;
		Compositor_CumulativeStats c = {};
		VRCompositor()->GetCumulativeStats(&c, sizeof(c));
		double d = frames ? frames : 1;
		printf("app %u, drawn by %u, state %d%s: grid %.2f to %.2f; %u frames, shown 1 2 3 4 5+ times: %u %u %u %u %u (0: %u), %u dropped; "
		       "GPU ms: the app %.1f, vrcompositor %.1f, in all %.1f; %.0f ms between its frames; "
		       "since its start %u presents, %u again, of them before it was uncovered %u, %u times out\n",
		       VRCompositor()->GetCurrentSceneFocusProcess(), VRCompositor()->GetLastFrameRenderer(), VRApplications()->GetSceneApplicationState(),
		       VROverlay()->IsDashboardVisible() ? ", dashboard" : "", low, high, frames, times[1], times[2], times[3], times[4], times[5],
		       times[0], dropped, gpu / d, own / d, all / d, every / d, c.m_nNumFramePresents, c.m_nNumReprojectedFrames,
		       c.m_nNumFramePresentsOnStartup, c.m_nNumTimedOut);
	}
	VR_Shutdown();
	return 0;
}
