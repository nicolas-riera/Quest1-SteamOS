// roomview-states SECONDS: the room view's states as q1-ptprovider sees them (src/camtap/roomview_steamvr.h), one line with
// the time of day at each change: a scene app runs, its picture shows, the grid's room view, the app's, and whether
// vrcompositor takes the cameras' frames (always, while a keyed stream shows). Read-only.
// Build: see roomview-freeze.sh.
#include "../../src/camtap/roomview_steamvr.h"

#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

int main(int argc, char **argv)
{
	vr::EVRInitError e = vr::VRInitError_None;
	vr::VR_Init(&e, vr::VRApplication_Background);
	roomview::SteamVr vrc;
	if (e != vr::VRInitError_None || !vrc.Init()) {
		fprintf(stderr, "no SteamVR (%d)\n", (int)e);
		return 1;
	}
	char last[128] = "";
	for (const time_t end = time(nullptr) + (argc > 1 ? atoi(argv[1]) : 60); time(nullptr) < end; usleep(20000)) {
		const roomview::State s = vrc.Get();
		timespec now;
		clock_gettime(CLOCK_REALTIME, &now);
		struct stat m = {}; // q1-ptprovider marks it four times a second while its frames are taken
		const bool taken = stat("/dev/shm/quest1-roomview.shown", &m) == 0 &&
		                   (now.tv_sec - m.st_mtim.tv_sec) + (now.tv_nsec - m.st_mtim.tv_nsec) * 1e-9 < 0.5;
		char l[128];
		snprintf(l, sizeof(l), "app %d shown %d, room view: grid %d app %d, %s", s.app, s.shown, s.grid, s.scene,
		         taken ? "VISIBLE" : "hidden");
		if (strcmp(l, last)) {
			char t[16];
			strftime(t, sizeof(t), "%H:%M:%S", localtime(&now.tv_sec));
			printf("%s.%03ld %s\n", t, now.tv_nsec / 1000000, l);
			fflush(stdout);
			strcpy(last, l);
		}
	}
	vr::VR_Shutdown();
	return 0;
}
