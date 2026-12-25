// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief The spectator's compiled shaders on the disk (quest1_spect_gpu.h, comp_window_mdp_spect.c).
 *
 * Its 24 pipelines were compiled at each start of a session. Under a Steam Link VR stream that took 15 to 22 s (worn, 2026-12-25): the PC saw
 * Steam's blue for so long, and the encoder, which waits 1.5 s for its buffers, had left by then: every picture went through a file and two more
 * copies until the session ended. Monado compiles them once, ahead, and every start takes them from here.
 *
 * One file: magic, size and hash of the data, and what they were compiled from and by (`key`: the shaders and the driver's own UUID), then the
 * data. Anything else than expected is no file.
 *
 * Nothing of Monado's in here: test_spect_cache.c.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SPECT_CACHE_MAGIC 0x31435053u // "SPC1"
#define SPECT_CACHE_MOST (8u << 20)

static inline uint64_t
spect_cache_hash(uint64_t h, const void *p, size_t n)
{
	const uint8_t *b = p;
	h = h != 0 ? h : 1469598103934665603ull;
	for (size_t i = 0; i < n; i++) {
		h = (h ^ b[i]) * 1099511628211ull;
	}
	return h;
}

//! The data of `path` (free it), NULL: none that `key` stands for
static inline void *
spect_cache_read(const char *path, uint64_t key, size_t *size)
{
	uint64_t hd[4]; // magic, key, size, hash
	void *data = NULL;
	*size = 0;
	FILE *f = fopen(path, "rbe");
	if (f == NULL) {
		return NULL;
	}
	if (fread(hd, sizeof(hd), 1, f) == 1 && hd[0] == SPECT_CACHE_MAGIC && hd[1] == key && hd[2] > 0 && hd[2] <= SPECT_CACHE_MOST) {
		data = malloc((size_t)hd[2]);
		if (data != NULL && fread(data, 1, (size_t)hd[2], f) == hd[2] && spect_cache_hash(0, data, (size_t)hd[2]) == hd[3]) {
			*size = (size_t)hd[2];
		} else {
			free(data);
			data = NULL;
		}
	}
	fclose(f);
	return data;
}

//! In one go: a file cut short by a power-off is never `path`
static inline bool
spect_cache_write(const char *dir, const char *path, uint64_t key, const void *data, size_t size)
{
	char tmp[256];
	if (data == NULL || size == 0 || size > SPECT_CACHE_MOST || snprintf(tmp, sizeof(tmp), "%s.new", path) >= (int)sizeof(tmp)) {
		return false;
	}
	mkdir(dir, 0755);
	const uint64_t hd[4] = {SPECT_CACHE_MAGIC, key, size, spect_cache_hash(0, data, size)};
	FILE *f = fopen(tmp, "wbe");
	if (f == NULL) {
		return false;
	}
	(void)!fchmod(fileno(f), 0644); // (whatever the service's umask: the driver reads this as root)
	bool ok = fwrite(hd, sizeof(hd), 1, f) == 1 && fwrite(data, 1, size, f) == size && fflush(f) == 0 && fsync(fileno(f)) == 0;
	ok = fclose(f) == 0 && ok;
	if (!ok || rename(tmp, path) != 0) {
		unlink(tmp);
		return false;
	}
	return true;
}
