// fakeremote <pid of the scene app>: TEST ONLY. What Steam Link VR tells vrcompositor 2.19.3 about the PC's SteamVR, for
// the stream simulator (streamsim.cpp), which is only a scene app: the chroma key passthrough allowed for that pid, and
// whether the PC's game shows ("show") or the PC's grid does ("grid", what a frozen game gives). Read from stdin, one word
// a line; ends at "quit" or at the end of the input, and clears what it set.
// Build: see roomview-freeze.sh. The pid word is at vrclient 2.19.3's place (docs/streaming.md, "The PC's chroma key").
#include <openvr.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

struct PathWrite // IVRPaths_002's, the layout of openvr's PathWrite_t
{
	uint64_t path;
	int writeType, setError;
	void *buf;
	uint32_t size, tag;
	int err;
	const char *pathStr;
	bool postEvents, valueChanged;
};
struct PathsTable
{
	int (*ReadPathBatch)(uint64_t, void *, uint32_t);
	int (*WritePathBatch)(uint64_t root, PathWrite *batch, uint32_t n);
	int (*StringToHandle)(uint64_t *handle, const char *path);
};
static PathsTable *g_paths;

static void Write(const char *path, uint32_t tag, const void *v, uint32_t size)
{
	uint64_t h = 0;
	g_paths->StringToHandle(&h, path);
	uint8_t buf[8];
	memcpy(buf, v, size);
	PathWrite w = {h, 0, 0, buf, size, tag, 0, nullptr, true, false};
	const int e = g_paths->WritePathBatch(0x600000000ull, &w, 1);
	printf("fakeremote: %s: %d %d\n", path, e, w.err);
	fflush(stdout);
}

static void PidWord(uint32_t pid)
{
	DIR *d = opendir("/dev/shm");
	while (dirent *de = d ? readdir(d) : nullptr) {
		struct stat st;
		const std::string p = std::string("/dev/shm/") + de->d_name;
		if (!strstr(de->d_name, "-Shm_") || stat(p.c_str(), &st) || st.st_size != 0xef3dc)
			continue;
		const int fd = open(p.c_str(), O_RDWR | O_CLOEXEC);
		if (fd >= 0 && pwrite(fd, &pid, 4, 0xc41c) == 4)
			printf("fakeremote: pid word set\n");
		if (fd >= 0)
			close(fd);
	}
	if (d)
		closedir(d);
}

int main(int argc, char **argv)
{
	const int32_t pid = argc > 1 ? atoi(argv[1]) : 0;
	vr::EVRInitError e = vr::VRInitError_None;
	vr::VR_Init(&e, vr::VRApplication_Background);
	if (!pid || e != vr::VRInitError_None)
		return 1;
	g_paths = (PathsTable *)vr::VR_GetGenericInterface("FnTable:IVRPaths_002", &e);
	if (!g_paths)
		return 1;
	const char *showing = "/vrlink/steamvr/remote_scene_app_showing", *chroma = "/vrlink/steamvr/chromakey_passthrough_client_pid";
	const uint8_t on = 1, off = 0;
	PidWord(pid);
	Write(showing, 4, &on, 1);
	Write(chroma, 2, &pid, 4);
	char l[64];
	while (fgets(l, sizeof(l), stdin) && strncmp(l, "quit", 4))
		Write(showing, 4, !strncmp(l, "show", 4) ? &on : &off, 1);
	const int32_t none = 0;
	Write(showing, 4, &off, 1);
	Write(chroma, 2, &none, 4);
	PidWord(0);
	vr::VR_Shutdown();
	return 0;
}
