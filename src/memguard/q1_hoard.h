// A compositor that keeps every picture it is given (q1-memguard). Its memory is in no process's resident size: pictures shared between programs are
// the kernel's (ION), and MemAvailable falls to nothing while nobody seems to have it. On 2026-12-29 SteamVR's vrcompositor kept those of an overlay
// that changed 8 times a second, 2.2 GB in a minute; the guard ended the game, then Steam's web UI, then found nothing more to end, and the
// headset did not answer any more. It is ended itself then, before anything else: SteamVR starts again within seconds, with all of it given back.
//
// The kernel counts them for each process that uses the GPU, in /sys/class/kgsl/kgsl/proc/PID/ion, in bytes.
// SPDX-License-Identifier: MIT
#pragma once

#include <stdio.h>
#include <stdlib.h>

// What it has otherwise is 210 to 330 MB (2026-12-29)
#define HOARD_MB 1200

static inline int hoard_is_one(long mb)
{
	return mb >= HOARD_MB;
}

// Nothing else has been left to end for this long and there is still no memory, whoever has it: SteamVR goes too. On 2026-12-29 the headset stayed
// that way for more than an hour, answered no key and no connection, and only the power button would have ended it
#define HOARD_LAST_S 20

static inline int hoard_last_resort(double nothing_since, double now)
{
	return nothing_since > 0 && now - nothing_since >= HOARD_LAST_S;
}

// Since when that is so; 0: it is over, as nothing was in danger any more for as long (danger_at: when it was last). The memory itself does not say it: 350
// to 380 MB are available during any stream. Until 2026-12-30 a moment without anything to end was remembered through hours of one, and the next time memory
// was short SteamVR went first, with a browser there to end.
static inline double hoard_nothing(double nothing_since, double danger_at, double now)
{
	return now - danger_at < HOARD_LAST_S ? nothing_since : 0;
}

// Megabytes of shared pictures of process `pid`; `root`: "/sys/class/kgsl/kgsl/proc". 0 when it has none, or is gone
static inline long hoard_mb(const char *root, int pid)
{
	char path[128];
	unsigned long long bytes = 0;
	snprintf(path, sizeof(path), "%s/%d/ion", root, pid);
	FILE *f = fopen(path, "re");
	if (!f)
		return 0;
	if (fscanf(f, "%llu", &bytes) != 1)
		bytes = 0;
	fclose(f);
	return (long)(bytes >> 20);
}
