/* smblinks.c: a link is seen as it is, never followed; no file system is a read-only one; everything else as before. */
#include "smblinks.c"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/vfs.h>
#include <unistd.h>

static int failed;
#define CHECK(what, cond) \
	do { \
		int ok = (cond); \
		printf("%s: %s\n", ok ? "ok" : "FAILED", what); \
		failed += !ok; \
	} while (0)

int main(void)
{
	char dir[] = "/tmp/smblinksXXXXXX";
	struct stat st;

	if (!mkdtemp(dir))
		return 2;
	int d = open(dir, O_RDONLY | O_DIRECTORY);
	close(openat(d, "file", O_CREAT | O_WRONLY, 0600));
	CHECK("setup", mkdirat(d, "sub", 0700) == 0 && symlinkat("file", d, "link") == 0 && symlinkat("sub", d, "dirlink") == 0);

	CHECK("a file", fstatat(d, "file", &st, 0) == 0 && S_ISREG(st.st_mode));
	CHECK("a folder", fstatat(d, "sub", &st, 0) == 0 && S_ISDIR(st.st_mode));
	CHECK("a link, asked for itself", fstatat(d, "link", &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode));
	errno = 0;
	CHECK("a link to a file points nowhere", fstatat(d, "link", &st, 0) == -1 && errno == ELOOP);
	errno = 0;
	CHECK("a link to a folder too", fstatat64(d, "dirlink", (struct stat64 *)&st, 0) == -1 && errno == ELOOP);
	errno = 0;
	CHECK("what is not there", fstatat(d, "none", &st, 0) == -1 && errno == ENOENT);

	// every file system mounted here, the read-only ones too (statfs is not ours: it says what they are)
	FILE *mounts = fopen("/proc/self/mounts", "r");
	char line[4096], at[2048];
	int seen = 0, ro = 0, wrong = 0;
	while (mounts && fgets(line, sizeof(line), mounts)) {
		struct statvfs v;
		struct statfs s;
		if (sscanf(line, "%*s %2047s", at) != 1 || statfs(at, &s) || statvfs(at, &v))
			continue;
		seen++;
		ro += (s.f_flags & ST_RDONLY) != 0;
		wrong += (v.f_flag & ST_RDONLY) || v.f_bsize != (unsigned long)s.f_bsize;
	}
	printf("%d file systems, %d read-only\n", seen, ro);
	CHECK("none is read-only", !wrong);
	CHECK("one that is not there", statvfs("/none/such", &(struct statvfs){0}) == -1);

	unlinkat(d, "link", 0), unlinkat(d, "dirlink", 0), unlinkat(d, "file", 0), unlinkat(d, "sub", AT_REMOVEDIR);
	rmdir(dir);
	return failed != 0;
}
