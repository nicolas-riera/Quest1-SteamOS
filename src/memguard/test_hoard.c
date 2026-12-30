// SPDX-License-Identifier: MIT
// What the kernel says of a process's shared pictures, and when it is far too much (q1_hoard.h).
#undef NDEBUG
#include "q1_hoard.h"

#include <assert.h>
#include <sys/stat.h>
#include <unistd.h>

static void put(const char *root, int pid, const char *text)
{
	char path[256];
	snprintf(path, sizeof(path), "%s/%d", root, pid);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/%d/ion", root, pid);
	FILE *f = fopen(path, "w");
	assert(f);
	fputs(text, f);
	fclose(f);
}

int main(void)
{
	char root[] = "/tmp/hoardXXXXXX";
	assert(mkdtemp(root));
	put(root, 7, "2358247424\n"); // vrcompositor on 2026-12-29
	put(root, 8, "325328896\n");
	put(root, 9, "\n");
	assert(hoard_mb(root, 7) == 2249 && hoard_is_one(hoard_mb(root, 7)));
	assert(hoard_mb(root, 8) == 310 && !hoard_is_one(hoard_mb(root, 8)));
	assert(hoard_mb(root, 9) == 0 && hoard_mb(root, 10) == 0 && !hoard_is_one(0));
	assert(!hoard_last_resort(0, 5000) && !hoard_last_resort(4990, 5000) && hoard_last_resort(4980, 5000));
	assert(hoard_nothing(4980, 4999, 5000) == 4980 && hoard_nothing(4980, 4985, 5000) == 4980); // it goes on, with a pause
	assert(hoard_nothing(100, 110, 5000) == 0 && hoard_nothing(0, 5000, 5000) == 0);
	for (int pid = 7; pid < 10; pid++) {
		char path[256];
		snprintf(path, sizeof(path), "%s/%d/ion", root, pid);
		unlink(path);
		snprintf(path, sizeof(path), "%s/%d", root, pid);
		rmdir(path);
	}
	return rmdir(root);
}
