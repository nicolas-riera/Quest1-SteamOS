// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_spect_cache.c: what quest1_spect_cache.h wrote is read again, and nothing else is.
// Build: gcc -std=gnu11 -O2 test_spect_cache.c -o test_spect_cache
#define _GNU_SOURCE
#include "quest1_spect_cache.h"

static int fails;
#define CHECK(c) ((c) ? (void)0 : (void)(fails++, fprintf(stderr, "line %d: %s\n", __LINE__, #c)))

int
main(void)
{
	char dir[] = "/tmp/spect-cache-XXXXXX", sub[64], path[80];
	if (mkdtemp(dir) == NULL) {
		return 1;
	}
	snprintf(sub, sizeof(sub), "%s/sub", dir);
	snprintf(path, sizeof(path), "%s/p", sub);
	uint8_t data[5000];
	for (size_t i = 0; i < sizeof(data); i++) {
		data[i] = (uint8_t)(i * 7);
	}
	size_t n = 1;
	CHECK(spect_cache_read(path, 5, &n) == NULL && n == 0);
	CHECK(!spect_cache_write(sub, path, 5, data, 0) && !spect_cache_write(sub, path, 5, NULL, 9));
	CHECK(spect_cache_write(sub, path, 5, data, sizeof(data))); // (the folder made on the way)
	uint8_t *r = spect_cache_read(path, 5, &n);
	CHECK(r != NULL && n == sizeof(data) && memcmp(r, data, n) == 0);
	free(r);
	CHECK(spect_cache_read(path, 6, &n) == NULL && n == 0); // another driver, or other shaders
	// written again over it
	CHECK(spect_cache_write(sub, path, 6, data, 100));
	r = spect_cache_read(path, 6, &n);
	CHECK(r != NULL && n == 100);
	free(r);
	// a byte of it changed, then the end missing
	FILE *f = fopen(path, "r+b");
	fseek(f, -1, SEEK_END);
	fputc(0xff, f);
	fclose(f);
	CHECK(spect_cache_read(path, 6, &n) == NULL && n == 0);
	CHECK(spect_cache_write(sub, path, 6, data, 100) && truncate(path, 60) == 0);
	CHECK(spect_cache_read(path, 6, &n) == NULL && n == 0);
	CHECK(truncate(path, 9) == 0 && spect_cache_read(path, 6, &n) == NULL);
	unlink(path);
	rmdir(sub);
	rmdir(dir);
	printf(fails ? "FAILED\n" : "ok\n");
	return fails != 0;
}
