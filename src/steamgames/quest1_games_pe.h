// quest1_games_pe.h: a game's Windows code stays a file's, which costs no memory once it is not used.
//
// Wine maps a section of a .dll from its file only if its place in the file is a multiple of 4 KB. Microsoft's linker uses 512, so Wine reads
// it into memory of the process's own: 42 MB of x86 code in Sopwith VR, hardly read again once it is translated, and it packs badly (1.7 : 1).
// Here such a read is answered with a mapping of an aligned copy, made once (~/.cache/quest1/pe). Pages that get written (relocations)
// become the process's own as before; the others the kernel can drop, and read again.
//
// Only for a read of 256 KB or more, from an odd place in a file that begins with "MZ", to whole pages of private memory of no file. If anything
// is otherwise, or fails, it is the plain read. QUEST1_PE_MAP=0 switches it off.
#ifndef QUEST1_GAMES_PE_H
#define QUEST1_GAMES_PE_H
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "quest1_games_waitv.h" // waitv_raw: a system call that no library sees

#define PE_LEAST (256 * 1024)
#define PE_PAGE 4096
#define PE_KEEP (1024ll << 20) //!< all copies together; more, and they are made anew
#ifndef PE_FREE // (its test needs less)
#define PE_FREE (1024ll << 20) //!< left on the disk
#endif

static ssize_t pe_read(int fd, void *to, size_t n, off_t at)
{
	const long r = waitv_raw(SYS_pread64, fd, (long)to, (long)n, (long)at, 0, 0);
	if (r < 0) {
		errno = (int)-r;
		return -1;
	}
	return r;
}

static bool pe_wanted(uintptr_t to, size_t n, off_t at)
{
	return n >= PE_LEAST && !(to & (PE_PAGE - 1)) && at > 0 && (at & (PE_PAGE - 1));
}

//! Whether a line of /proc/self/maps is memory of the process alone, of no file, that it may read and write; its range.
static bool pe_own(const char *line, uintptr_t *from, uintptr_t *end)
{
	unsigned long long a, b, inode;
	char mode[8];
	if (sscanf(line, "%llx-%llx %7s %*s %*s %llu", &a, &b, mode, &inode) != 4)
		return false;
	*from = (uintptr_t)a;
	*end = (uintptr_t)b;
	return mode[0] == 'r' && mode[1] == 'w' && mode[3] == 'p' && inode == 0;
}

//! Whether all of [to, to+n) is such memory: a mapping put over anything else would be wrong.
static bool pe_all_own(uintptr_t to, size_t n)
{
	FILE *f = fopen("/proc/self/maps", "re");
	char line[512];
	uintptr_t next = to, from, end;
	while (f && next < to + n && fgets(line, sizeof(line), f)) {
		const bool own = pe_own(line, &from, &end);
		if (!strchr(line, '\n')) // a long path: the rest of its line
			for (int c; (c = fgetc(f)) != EOF && c != '\n';)
				;
		if (own && from <= next && next < end)
			next = end;
	}
	if (f)
		fclose(f);
	return next >= to + n;
}

//! The copy's name, which q1-sndsim finds a module by (sndsim_is_cached in quest1_sndsim.h: the inode is its second part): another file, another state of it or another piece has another one. The start is the same for the same piece of the same file.
static void pe_name(char *name, size_t size, const struct stat *s, off_t at, size_t n, size_t *start)
{
	const int k = snprintf(name, size, "%llx-%llx-%llx-%zx-", (unsigned long long)s->st_dev, (unsigned long long)s->st_ino, (unsigned long long)at, n);
	*start = (size_t)k;
	snprintf(name + k, size - (size_t)k, "%llx-%llx.%lx-%llx.%lx", (unsigned long long)s->st_size, (unsigned long long)s->st_mtim.tv_sec, s->st_mtim.tv_nsec,
	         (unsigned long long)s->st_ctim.tv_sec, s->st_ctim.tv_nsec);
}

//! Takes away the copies of an earlier state of this piece, or all of them once they are too large. (One in use stays until it is let go.)
static void pe_tidy(int dir, const char *name, size_t start)
{
	const int again = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	DIR *d = again >= 0 ? fdopendir(again) : NULL;
	if (!d) {
		if (again >= 0)
			close(again);
		return;
	}
	long long all = 0;
	struct stat s;
	for (int round = 0; round < 2; round++, rewinddir(d))
		for (struct dirent *e; (e = readdir(d));) {
			if (e->d_name[0] == '.')
				continue;
			if (round == 0)
				all += fstatat(dir, e->d_name, &s, AT_SYMLINK_NOFOLLOW) ? 0 : (long long)s.st_size;
			else if (all > PE_KEEP || !strncmp(e->d_name, name, start))
				unlinkat(dir, e->d_name, 0);
		}
	closedir(d);
}

//! ~/.cache/quest1/pe, or -1.
static int pe_folder(void)
{
	const char *home = getenv("HOME");
	char p[512];
	if (!home || home[0] != '/' || (size_t)snprintf(p, sizeof(p), "%s/.cache/quest1/pe", home) >= sizeof(p))
		return -1;
	for (char *c = p + strlen(home) + 1; (c = strchr(c, '/')); *c++ = '/') {
		*c = 0;
		mkdir(p, 0700);
	}
	mkdir(p, 0700);
	return open(p, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}

//! Writes the piece to a file of its own, whole pages. It gets its name when it is complete and on the disk.
static bool pe_copy(int dir, const char *name, int fd, off_t at, size_t n)
{
	struct statvfs v;
	char temp[64], buf[32768];
	if (fstatvfs(dir, &v) || (long long)v.f_bavail * (long long)v.f_frsize < PE_FREE + (long long)n)
		return false;
	snprintf(temp, sizeof(temp), ".%ld.%lx", (long)getpid(), (unsigned long)(uintptr_t)buf);
	const int out = openat(dir, temp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (out < 0)
		return false;
	bool ok = true;
	for (size_t done = 0; ok && done < n;) {
		const ssize_t r = pe_read(fd, buf, n - done < sizeof(buf) ? n - done : sizeof(buf), at + (off_t)done);
		ok = r > 0 && write(out, buf, (size_t)r) == r;
		done += ok ? (size_t)r : 0;
	}
	ok = ok && !fsync(out);
	ok = !close(out) && ok && !renameat(dir, temp, dir, name);
	if (!ok)
		unlinkat(dir, temp, 0);
	return ok;
}

//! Maps the piece over `to` if it can: whole pages of it, their number of bytes. 0: nothing was changed.
static size_t pe_map(int fd, void *to, size_t n, off_t at)
{
	struct stat s, after, c;
	char magic[2], name[200];
	size_t start;
	const size_t whole = n & ~(size_t)(PE_PAGE - 1);
	const char *off = getenv("QUEST1_PE_MAP");
	if ((off && off[0] == '0') || fstat(fd, &s) || !S_ISREG(s.st_mode) || at + (off_t)n > s.st_size)
		return 0;
	if (pe_read(fd, magic, 2, 0) != 2 || memcmp(magic, "MZ", 2) || !pe_all_own((uintptr_t)to, whole))
		return 0;
	const int dir = pe_folder();
	if (dir < 0)
		return 0;
	pe_name(name, sizeof(name), &s, at, whole, &start);
	int copy = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (copy < 0) {
		pe_tidy(dir, name, start);
		// (written to while it was copied: not to be trusted)
		if (pe_copy(dir, name, fd, at, whole) && (fstat(fd, &after) || memcmp(&after.st_ctim, &s.st_ctim, sizeof(s.st_ctim)) || after.st_size != s.st_size))
			unlinkat(dir, name, 0);
		copy = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	}
	close(dir);
	if (copy < 0)
		return 0;
	const bool ok = !fstat(copy, &c) && c.st_size == (off_t)whole && c.st_uid == geteuid() &&
	                mmap(to, whole, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_FIXED, copy, 0) == to;
	close(copy);
	return ok ? whole : 0;
}

//! pread, for Wine.
static ssize_t pe_pread(int fd, void *to, size_t n, off_t at)
{
	if (!pe_wanted((uintptr_t)to, n, at))
		return pe_read(fd, to, n, at);
	const int before = errno;
	const size_t mapped = pe_map(fd, to, n, at);
	errno = before;
	if (mapped == n)
		return (ssize_t)n;
	const ssize_t rest = pe_read(fd, (char *)to + mapped, n - mapped, at + (off_t)mapped);
	return rest < 0 ? (mapped ? (ssize_t)mapped : -1) : (ssize_t)mapped + rest;
}
#endif
