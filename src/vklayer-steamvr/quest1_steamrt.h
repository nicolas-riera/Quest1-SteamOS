// quest1_steamrt.h: our files seen from inside Steam's container (pressure-vessel, which every Proton game runs in).
//
// The container has a /usr of its own. Steam moves the libraries of LD_PRELOAD to the headset's /usr, which it shows at /run/host,
// but not a path that one of them opens by itself: until 2026-12-26 our redirect sent the games' libvulkan.so.1 to a file that is
// not there, so a Proton game found no Vulkan at all.
#ifndef QUEST1_STEAMRT_H
#define QUEST1_STEAMRT_H
#include <stdio.h>
#include <unistd.h>

//! `path`, or the same file under `host` when only that one is there.
static inline const char *q1_steamrt_path_at(const char *path, const char *host, char *buf, size_t size)
{
	if (path[0] != '/' || access(path, R_OK) == 0)
		return path;
	int n = snprintf(buf, size, "%s%s", host, path);
	return n > 0 && (size_t)n < size && access(buf, R_OK) == 0 ? buf : path;
}

static inline const char *q1_steamrt_path(const char *path, char *buf, size_t size)
{
	return q1_steamrt_path_at(path, "/run/host", buf, size);
}
#endif
