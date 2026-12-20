// Quest1-SteamOS shim (constellation/NOTICE.md): only the tracker's own timing statistics read it (compiled out)
#pragma once
#include <stdint.h>
#ifndef _WIN32
#include <time.h>
#endif
static inline uint64_t
os_monotonic_get_ns(void)
{
#ifdef _WIN32
	return 0;
#else
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}
