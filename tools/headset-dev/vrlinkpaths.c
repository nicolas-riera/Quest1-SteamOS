// vrlinkpaths: print vrlink's /vrlink/steamvr/* paths each time one changes, with the time of day (read-only).
// vrcompositor 2.19.3 puts the room view under a Steam Link VR stream only while
// chromakey_passthrough_client_pid is the submitting app's pid, and its room view button takes the underlay path only
// while remote_scene_app_showing is false (docs/streaming.md, "The PC's chroma key"). Run on the headset as steamos:
//   gcc -O2 -o vrlinkpaths vrlinkpaths.c -ldl && runuser -u steamos -- ./vrlinkpaths [seconds]
// Needs SteamVR running; connects as a background app. Only the public C fn table of IVRPaths_002 is used.
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef uint64_t PathHandle_t;
typedef uint32_t PropertyTypeTag_t;
struct PathRead_t {
	PathHandle_t ulPath;
	void *pvBuffer;
	uint32_t unBufferSize;
	PropertyTypeTag_t unTag;
	uint32_t unRequiredBufferSize;
	int eError;
	char *pszPath;
};
struct VR_IVRPaths_FnTable {
	int (*ReadPathBatch)(uint64_t root, struct PathRead_t *batch, uint32_t n);
	int (*WritePathBatch)(uint64_t root, void *batch, uint32_t n);
	int (*StringToHandle)(PathHandle_t *handle, const char *path);
	int (*HandleToString)(PathHandle_t handle, char *buf, uint32_t size, uint32_t *used);
};

static const char *paths[] = {
	"/vrlink/steamvr/remote_roomview_enabled",
	"/vrlink/steamvr/remote_roomview_translucent",
	"/vrlink/steamvr/chromakey_passthrough_client_pid",
	"/vrlink/steamvr/remote_chromakey_noise_floor",
	"/vrlink/steamvr/remote_scene_app_showing",
};
enum { N = sizeof(paths) / sizeof(paths[0]) };

int main(int argc, char **argv)
{
	int seconds = argc > 1 ? atoi(argv[1]) : 3600;
	void *lib = dlopen("/opt/steamvr/bin/linuxarm64/libopenvr_api.so", RTLD_NOW);
	if (!lib) {
		fprintf(stderr, "%s\n", dlerror());
		return 1;
	}
	intptr_t (*init)(int *, int, const char *) = (intptr_t(*)(int *, int, const char *))dlsym(lib, "VR_InitInternal2");
	intptr_t (*get)(const char *, int *) = (intptr_t(*)(const char *, int *))dlsym(lib, "VR_GetGenericInterface");
	int err = 0;
	if (!init || !get) {
		fprintf(stderr, "no VR_InitInternal2 / VR_GetGenericInterface\n");
		return 1;
	}
	init(&err, 3 /* VRApplication_Background */, NULL);
	if (err) {
		fprintf(stderr, "VR_InitInternal2: %d\n", err);
		return 1;
	}
	struct VR_IVRPaths_FnTable *p = (struct VR_IVRPaths_FnTable *)get("FnTable:IVRPaths_002", &err);
	if (!p || err) {
		fprintf(stderr, "IVRPaths_002: %d\n", err);
		return 1;
	}
	PathHandle_t h[N];
	for (int i = 0; i < N; i++)
		p->StringToHandle(&h[i], paths[i]);
	char last[N][64] = {{0}};
	for (time_t end = time(NULL) + seconds; time(NULL) < end; usleep(250000)) {
		uint8_t buf[N][16];
		struct PathRead_t r[N];
		memset(buf, 0, sizeof(buf));
		memset(r, 0, sizeof(r));
		for (int i = 0; i < N; i++) {
			r[i].ulPath = h[i];
			r[i].pvBuffer = buf[i];
			r[i].unBufferSize = sizeof(buf[i]);
		}
		p->ReadPathBatch(0x600000000ull, r, N); // the root vrcompositor reads them from
		for (int i = 0; i < N; i++) {
			char now[64];
			if (r[i].eError)
				snprintf(now, sizeof(now), "error %d", r[i].eError);
			else if (r[i].unTag == 2) // int32
				snprintf(now, sizeof(now), "%d", *(int32_t *)buf[i]);
			else if (r[i].unTag == 1) // float
				snprintf(now, sizeof(now), "%g", *(float *)buf[i]);
			else
				snprintf(now, sizeof(now), "tag %u: %02x", r[i].unTag, buf[i][0]);
			if (strcmp(now, last[i])) {
				time_t t = time(NULL);
				struct tm tm;
				localtime_r(&t, &tm);
				printf("%02d:%02d:%02d %s = %s\n", tm.tm_hour, tm.tm_min, tm.tm_sec, paths[i], now);
				fflush(stdout);
				strcpy(last[i], now);
			}
		}
	}
	return 0;
}
