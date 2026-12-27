// quest1_fewprocs.h: Steam's browser runs its sound service itself, not in a process of its own.
//
// Chromium starts a program for it. Next to what it does, such a process holds its own copy of all that the loader writes into as it starts:
// 9 MB of libcef.so's tables of addresses, some 3 MB of the other libraries', and Chromium's own start: 14 MB that are only its own, for 2 in
// use (2026-12-27). Chromium has a feature to keep it in the browser process, as it does on phones. Steam gives the browser its list of the
// features that are off as an argument; ours goes behind them, before the program's main sees it. A Steam that gives no such list starts as
// Valve ships it.
//
// NOT the network service (NetworkServiceInProcess2), which would be another 15 MB: in Steam's browser process every TLS handshake fails
// ("handshake failed ... net_error -107"), the UI's scripts never reach the client over their web socket, and none of its windows opens.
// Tried on the headset, 2026-12-27.
#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const FEWPROCS[][2] = {
	{"--disable-features=", "AudioServiceOutOfProcess"},
};

//! Whether the comma-separated list has the feature.
static inline int fewprocs_has(const char *list, const char *feature)
{
	const size_t n = strlen(feature);
	for (const char *p = list; (p = strstr(p, feature)); p += n)
		if ((p == list || p[-1] == ',') && (!p[n] || p[n] == ','))
			return 1;
	return 0;
}

//! Adds the features to the browser's arguments; how many are there then (the browser starts itself anew once, with these arguments:
//! src/v4l2shim/quest1_streamclient.c). Chromium takes the last list of a kind.
static inline int fewprocs_arguments(int argc, char **argv)
{
	int there = 0;
	for (size_t k = 0; k < sizeof(FEWPROCS) / sizeof(*FEWPROCS); k++) {
		const char *const list = FEWPROCS[k][0], *const feature = FEWPROCS[k][1];
		const size_t n = strlen(list);
		int at = 0;
		for (int i = 1; i < argc && argv[i]; i++) {
			if (!strcmp(argv[i], "--"))
				break;
			if (!strncmp(argv[i], list, n))
				at = i;
		}
		if (!at)
			continue;
		if (fewprocs_has(argv[at] + n, feature)) {
			there++;
			continue;
		}
		const size_t size = strlen(argv[at]) + strlen(feature) + 2;
		char *const longer = malloc(size); // the program's for as long as it runs
		if (!longer)
			continue;
		snprintf(longer, size, "%s%s%s", argv[at], argv[at][n] ? "," : "", feature);
		argv[at] = longer;
		there++;
	}
	return there;
}
