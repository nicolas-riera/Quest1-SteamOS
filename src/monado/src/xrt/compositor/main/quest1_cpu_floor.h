// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief The big cores' lowest clock while the panels show the VR stack (comp_window_mdp_panels.c).
 *
 * Meta's power HAL does the same in VR (/vendor/etc/powerhint.json: VR_MODE_CPU_2 pins the big cluster at
 * 1651.2 MHz). The interactive governor samples the load every 20 ms, so it sees the 72 Hz bursts of the warp,
 * vrcompositor's render thread and the Vulkan layer's submit thread as a light load and keeps the cluster at
 * 300-500 MHz most of the time; each burst then runs at a fifth of the top clock.
 *
 * 2026-12-20, panels on, dashboard, same boot, 20 s windows (governor / floor / governor): the warp's CPU 5.29 / 3.66 /
 * 5.21 ms a vsync (its mesh 1.38 / 0.44 / 1.32 ms, its GPU wait 3.25 / 2.86 / 3.24 ms), vrcompositor's frames reaching
 * the warp's tick 10 ms or more after it 235 / 3 / 197 in 20 s, its present-to-rendered 7.36 / 6.97 / 7.26 ms.
 *
 * A floor only: the governor still goes higher, and the thermal limits, which lower scaling_max_freq, still win over
 * it (cpufreq keeps min <= max). Off, the floor goes back to the cluster's own lowest clock (cpuinfo_min_freq).
 *
 * No Monado in here: test_cpu_floor.c checks it on the PC (tests/test_native.py).
 */
#pragma once

#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <unistd.h>

#define Q1_VR_BIG_MIN_KHZ 1651200L

/*!
 * Sets (on) or clears (off) the big cluster's floor under `cpu_dir` (/sys/devices/system/cpu). The cluster is cores
 * 4-7 and shares one policy: written through the first of them that has one (an offline core has none).
 * Returns the value written, or -1 when nothing could be.
 */
static inline long
q1_cpu_floor(const char *cpu_dir, bool on)
{
	for (int c = 4; c < 8; c++) {
		char path[256];
		long khz = Q1_VR_BIG_MIN_KHZ;
		if (!on) {
			snprintf(path, sizeof(path), "%s/cpu%d/cpufreq/cpuinfo_min_freq", cpu_dir, c);
			FILE *f = fopen(path, "r");
			if (f == NULL) {
				continue;
			}
			int n = fscanf(f, "%ld", &khz);
			fclose(f);
			if (n != 1) {
				continue;
			}
		}
		snprintf(path, sizeof(path), "%s/cpu%d/cpufreq/scaling_min_freq", cpu_dir, c);
		int fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC); // (O_TRUNC for the test's plain files)
		if (fd < 0) {
			continue;
		}
		char buf[24];
		int len = snprintf(buf, sizeof(buf), "%ld", khz);
		bool ok = write(fd, buf, (size_t)len) == len;
		close(fd);
		return ok ? khz : -1;
	}
	return -1;
}
