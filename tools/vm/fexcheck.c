/* fexcheck.c: what FEX's Linux side needs of the kernel (issue #69), as the init of a small machine in QEMU (fexcheck.sh), or on the headset as a
 * program run by root: reads of the CPU's ID registers with HWCAP_CPUID (kernel/cpuid_emul.c), MAP_FIXED_NOREPLACE, openat2. Each is held against
 * what Linux gives, also in what it refuses. A kernel has all three or none: "NONE HERE" is the answer of one without.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#define NOREPLACE 0x100000
#define SYS_OPENAT2 437
enum { NO_XDEV = 1, NO_MAGICLINKS = 2, NO_SYMLINKS = 4, BENEATH = 8, IN_ROOT = 16 };
struct how { uint64_t flags, mode, resolve; };

static int bad;
#define CHECK(c, ...) do { if (!(c)) { bad++; printf("BAD line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)

/* ---- the ID registers ---- */
static sigjmp_buf back;
static void ill(int s) { siglongjmp(back, s); }
static uint32_t *code;	/* mrs x0, <register>; ret */

/* 0 and the value, or the signal */
static int id_reg(int op0, int op1, int crn, int crm, int op2, uint64_t *v)
{
	int s;

	code[0] = 0xd5200000 | op0 << 19 | op1 << 16 | crn << 12 | crm << 8 | op2 << 5;
	code[1] = 0xd65f03c0;
	__builtin___clear_cache((char *)code, (char *)(code + 2));
	s = sigsetjmp(back, 1);
	if (!s)
		*v = ((uint64_t (*)(uint64_t))code)(0xdead);
	return s;
}

static int on_cpu(int n)
{
	cpu_set_t c;

	CPU_ZERO(&c);
	CPU_SET(n, &c);
	return sched_setaffinity(0, sizeof(c), &c);
}

/* "CPU part" and the others of /proc/cpuinfo for this CPU, as MIDR_EL1 has them */
static uint64_t midr_of(int cpu)
{
	FILE *f = fopen("/proc/cpuinfo", "r");
	unsigned long v, midr = 0;
	int now = -1;
	char l[512];

	while (f && fgets(l, sizeof(l), f)) {
		sscanf(l, "processor : %d", &now);
		if (now != cpu)
			continue;
		if (sscanf(l, "CPU implementer : %lx", &v) == 1) midr |= v << 24;
		if (sscanf(l, "CPU variant : %lx", &v) == 1) midr |= v << 20;
		if (sscanf(l, "CPU part : %lx", &v) == 1) midr |= v << 4;
		if (sscanf(l, "CPU revision : %ld", &v) == 1) midr |= v;
	}
	if (f)
		fclose(f);
	return midr | 0xf << 16;
}

static void id_registers(void)
{
	static const struct { int crm, op2, shift, bit, bit2; const char *name; } field[] = {
		{ 6, 0, 4, 3, 4, "AES" }, { 6, 0, 8, 5, -1, "SHA1" }, { 6, 0, 12, 6, -1, "SHA2" }, { 6, 0, 16, 7, -1, "CRC32" }, { 6, 0, 20, 8, -1, "Atomic" },
	};
	unsigned long hwcap = getauxval(AT_HWCAP);
	uint64_t v, first[4][8] = { { 0 } };
	int cpu, crm, op2, i, n = sysconf(_SC_NPROCESSORS_ONLN);
	cpu_set_t all;
	char l[512];
	FILE *f;

	code = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	signal(SIGILL, ill);
	sched_getaffinity(0, sizeof(all), &all);
	for (cpu = 0; cpu < n; cpu++) {
		CHECK(!on_cpu(cpu), "CPU %d: %s", cpu, strerror(errno));
		CHECK(!id_reg(3, 0, 0, 0, 0, &v) && v == midr_of(cpu), "CPU %d: MIDR %lx, /proc/cpuinfo %lx", cpu, v, midr_of(cpu));
		CHECK(!id_reg(3, 0, 0, 0, 5, &v) && v == 1u << 31, "MPIDR %lx: which CPU is not to be told", v);
		CHECK(!id_reg(3, 0, 0, 0, 6, &v) && v == 0, "REVIDR %lx", v);
		for (crm = 4; crm < 8; crm++)
			for (op2 = 0; op2 < 8; op2++) {
				uint64_t want;

				CHECK(!id_reg(3, 0, 0, crm, op2, &v), "S3_0_C0_C%d_%d: a signal", crm, op2);
				if (!cpu)
					first[crm - 4][op2] = v;
				CHECK(v == first[crm - 4][op2], "S3_0_C0_C%d_%d: %lx on CPU %d, %lx on CPU 0", crm, op2, v, cpu, first[crm - 4][op2]);
				/* all but ISAR0 is known beforehand, from Linux's table of what it hides */
				want = crm == 4 && op2 == 0 ? 0x11 | (hwcap & 1 ? 0 : 0xf << 16) | (hwcap & 2 ? 0 : 0xf << 20) :
				       crm == 5 && op2 == 0 ? 6 : crm == 7 && op2 == 0 ? 0xff000000 : 0;
				if (crm == 4 && op2 == 0 && (hwcap & 0x600) == 0)
					CHECK((v & 0xff0000) == (want & 0xff0000), "PFR0 %lx: half precision, which HWCAP does not have", v);
				if (crm != 6 || op2)
					CHECK(v == want, "S3_0_C0_C%d_%d: %lx, not %lx", crm, op2, v, want);
			}
		/* AArch32's (CRm 1 to 3), what has no name near MIDR, and what is not for programs */
		for (crm = 0; crm < 16; crm++)
			for (op2 = 0; op2 < 8; op2++)
				if (crm < 4 || crm > 7)
					if (crm || (op2 != 0 && op2 != 5 && op2 != 6))
						CHECK(id_reg(3, 0, 0, crm, op2, &v) == SIGILL, "S3_0_C0_C%d_%d: %lx, not SIGILL", crm, op2, v);
		CHECK(id_reg(3, 0, 1, 0, 0, &v) == SIGILL, "SCTLR_EL1 was read");
		CHECK(id_reg(1, 0, 0, 0, 0, &v) == SIGILL, "a write to MIDR_EL1 went through");
	}
	sched_setaffinity(0, sizeof(all), &all);
	v = first[2][0];
	for (i = 0; i < 5; i++) {
		int has = v >> field[i].shift & 0xf;

		CHECK(!!has == !!(hwcap & 1 << field[i].bit), "ISAR0 %lx: %s is %d, HWCAP %lx", v, field[i].name, has, hwcap);
		if (field[i].bit2 > 0)
			CHECK((has == 2) == !!(hwcap & 1 << field[i].bit2), "ISAR0 %lx: PMULL, HWCAP %lx", v, hwcap);
	}
	CHECK(!(v & ~0xfffff0ull), "ISAR0 %lx has what HWCAP has no name for here", v);
	{
		uint64_t before = 0x1234, after;

		if (!sigsetjmp(back, 1)) {
			__asm__ volatile("mov x9, %1\nmrs xzr, s3_0_c0_c0_0\nmov %0, x9" : "=r"(after) : "r"(before) : "x9");
			CHECK(after == before, "a read into xzr changed another register");
		} else
			CHECK(0, "a read into xzr: a signal");
	}
	f = fopen("/proc/cpuinfo", "r");
	while (f && fgets(l, sizeof(l), f) && strncmp(l, "Features", 8))
		;
	CHECK(strstr(l, " cpuid") && !strstr(l, "hp"), "%s", l);
	if (f)
		fclose(f);
	printf("ID registers: ISAR0 %lx PFR0 %lx, HWCAP %lx, %d CPUs\n", v, first[0][0], hwcap, n);
	signal(SIGILL, SIG_DFL);
	munmap(code, 4096);
}

/* ---- MAP_FIXED_NOREPLACE ---- */
enum { P = 4096, ANON = MAP_PRIVATE | MAP_ANONYMOUS };
static char *there;
static long map_at(char *at, size_t len, int flags)
{
	char *r = mmap(at, len, PROT_READ | PROT_WRITE, flags, -1, 0);

	return r == MAP_FAILED ? -errno : r == at ? 0 : 1; /* 1: elsewhere */
}
static pthread_barrier_t line;
static void *taker(void *p)
{
	pthread_barrier_wait(&line);
	*(long *)p = map_at(there, 4 * P, ANON | NOREPLACE);
	return NULL;
}

static void noreplace(void)
{
	long r[8];
	pthread_t t[8];
	int i, round, fd, st;
	char *a = mmap(NULL, 64 * P, PROT_NONE, ANON, -1, 0), *f;

	munmap(a, 64 * P);
	a += 16 * P;
#define IS(want, at, len, flags) do { long r_ = map_at(at, len, flags); CHECK(r_ == (want), "got %ld, not %d", r_, want); } while (0)
	IS(0, a, 16 * P, ANON | NOREPLACE);
	strcpy(a, "kept"); strcpy(a + 15 * P, "kept");
	IS(-EEXIST, a, 16 * P, ANON | NOREPLACE);			/* the same */
	IS(-EEXIST, a + 4 * P, P, ANON | NOREPLACE);			/* inside */
	IS(-EEXIST, a + 15 * P, 4 * P, ANON | NOREPLACE);		/* its end */
	IS(-EEXIST, a - 2 * P, 3 * P, ANON | NOREPLACE);		/* begins before it: Linux 4.17 took this one */
	IS(-EEXIST, a - 2 * P, 20 * P, ANON | NOREPLACE);		/* around it */
	IS(-EEXIST, a, 1, ANON | NOREPLACE);				/* less than a page is a page */
	IS(-EEXIST, a, P, ANON | NOREPLACE | MAP_FIXED);		/* the careful one of the two wins */
	CHECK(!strcmp(a, "kept") && !strcmp(a + 15 * P, "kept"), "what was there is gone");
	IS(0, a + 16 * P, P, ANON | NOREPLACE);				/* right behind */
	IS(0, a - P, P, ANON | NOREPLACE);				/* right before */
	munmap(a + 4 * P, 2 * P);
	IS(-EEXIST, a + 4 * P, 3 * P, ANON | NOREPLACE);		/* a hole that is too small */
	IS(0, a + 4 * P, 2 * P, ANON | NOREPLACE);			/* fills it */
	IS(0, a, P, ANON | MAP_FIXED);					/* MAP_FIXED still replaces */
	CHECK(!*a, "MAP_FIXED did not replace");
	IS(1, a, P, ANON);						/* a hint is still a hint */
	IS(-EINVAL, a + 40 * P + 7, P, ANON | NOREPLACE);
	IS(-EINVAL, a + 40 * P, 0, ANON | NOREPLACE);
	IS(-ENOMEM, a + 40 * P, -P, ANON | NOREPLACE);
	IS(-ENOMEM, (char *)(1ul << 47), P, ANON | NOREPLACE);		/* past the 39 bits: what FEX looks for */
	IS(-ENOMEM, (char *)(1ul << 39), P, ANON | NOREPLACE);
	fd = open("/proc/self/exe", O_RDONLY);
	f = mmap(a + 40 * P, P, PROT_READ, MAP_PRIVATE | NOREPLACE, fd, 0);
	CHECK(f == a + 40 * P && !memcmp(f, "\177ELF", 4), "a file: %p %s", f, strerror(errno));
	f = mmap(a + 40 * P, P, PROT_READ, MAP_SHARED | NOREPLACE, fd, 0);
	CHECK(f == MAP_FAILED && errno == EEXIST, "a file, on another: %p", f);
	close(fd);
	munmap(a - 16 * P, 64 * P);

	there = (char *)0x20000000ul;	/* where no thread's stack comes */
	pthread_barrier_init(&line, NULL, 8);
	for (round = 0; round < 200; round++) {
		int got = 0;

		for (i = 0; i < 8; i++)
			pthread_create(&t[i], NULL, taker, &r[i]);
		for (i = 0; i < 8; i++) {
			pthread_join(t[i], NULL);
			got += r[i] == 0;
			CHECK(r[i] == 0 || r[i] == -EEXIST, "a thread got %ld", r[i]);
		}
		CHECK(got == 1, "%d threads of 8 got the same range", got);
		munmap(there, 4 * P);
	}
	if (!fork()) {
		if (setuid(1000))
			_exit(9);
		_exit(map_at(0, P, ANON | NOREPLACE) != -EPERM); /* vm.mmap_min_addr */
	}
	wait(&st);
	CHECK(!st, "page 0 as a user: %x", st);
	puts("MAP_FIXED_NOREPLACE: looked at");
}

/* ---- openat2 ---- */
static int root;	/* /t/root, O_PATH as FEX has it */
static long open2(int dir, const char *path, uint64_t flags, uint64_t mode, uint64_t resolve)
{
	struct how h = { flags, mode, resolve };
	long r = syscall(SYS_OPENAT2, dir, path, &h, sizeof(h));

	return r < 0 ? -errno : r;
}
static char what[256];
/* what a file says, or the error */
static const char *says(long fd)
{
	int n;

	if (fd < 0)
		return strcpy(what, strerror(-fd));
	n = read(fd, what, sizeof(what) - 1);
	if (n < 0)
		n = sprintf(what, "read: %s", strerror(errno));
	what[n] = 0;
	close(fd);
	return what;
}
static void file(const char *path, const char *text)
{
	int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0644);

	CHECK(fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text), "%s: %s", path, strerror(errno));
	close(fd);
}
#define SAYS(want, dir, path, resolve) do { const char *s_ = says(open2(dir, path, O_RDONLY, 0, resolve)); \
	CHECK(!strcmp(s_, want), "%s with %x: \"%s\", not \"%s\"", path, (int)(resolve), s_, want); } while (0)
#define FAILS(want, call) do { long r_ = (call); CHECK(r_ == -(want), "%s: %ld, not %s", #call, r_, strerror(want)); if (r_ >= 0) close(r_); } while (0)

static volatile int stop;
static void *renames(void *p)
{
	(void)p;
	while (!stop) {
		syscall(SYS_renameat2, AT_FDCWD, "/t/root/a/moves", AT_FDCWD, "/t/out/moves", 2 /* RENAME_EXCHANGE */);
	}
	return NULL;
}
static void *mounts(void *p)
{
	(void)p;
	while (!stop) {
		mount("none", "/t/other", "tmpfs", 0, 0);
		umount("/t/other");
	}
	return NULL;
}

static void race(void *(*other)(void *), const char *name)
{
	int again = 0, good = 0, out = 0, i;
	char path[512] = "";
	pthread_t t;

	/* down and up again, over the folder that moves: each time it is a way out for who follows its ".." from the other side, to /t, where the
	 * same path goes on to another "secret" */
	for (i = 0; i < 15; i++)
		strcat(path, "a/moves/b/../../../");
	strcat(path, "secret");

	stop = 0;
	pthread_create(&t, NULL, other, NULL);
	for (i = 0; i < 20000; i++) {
		long fd = open2(root, path, O_RDONLY, 0, IN_ROOT);

		if (fd == -EAGAIN)
			again++;
		else if (!strcmp(says(fd), "inside"))
			good++;
		else
			out++;
	}
	stop = 1;
	pthread_join(t, NULL);
	printf("openat2 with %s meanwhile: %d inside, %d EAGAIN, %d OUTSIDE\n", name, good, again, out);
	CHECK(!out, "%d ways out of the root", out);
	CHECK(good && again, "no race was seen: %d %d", good, again);
}

static void openat2_call(void)
{
	char big[8192] = { 0 }, p[64];
	struct how *h = (struct how *)big;
	struct stat a, b;
	long fd, fd2;

	mkdir("/t", 0755);
	CHECK(!mount("t", "/t", "tmpfs", 0, 0), "tmpfs: %s", strerror(errno));
	mkdir("/t/root", 0755); mkdir("/t/out", 0755); mkdir("/t/other", 0755); mkdir("/t/root/a", 0755); mkdir("/t/root/a/moves", 0755);
	mkdir("/t/out/moves", 0755); mkdir("/t/out/moves/b", 0755); mkdir("/t/a", 0755); mkdir("/t/a/moves", 0755); mkdir("/t/a/moves/b", 0755);
	mkdir("/t/root/a/moves/b", 0755); mkdir("/t/root/proc", 0755); mkdir("/t/root/mnt", 0755); mkdir("/t/root/etc", 0755);
	file("/t/secret", "OUTSIDE"); file("/secret", "OUTSIDE"); file("/t/root/secret", "inside"); file("/t/root/a/f", "f"); file("/t/root/etc/e", "e of the root");
	symlink("/secret", "/t/root/a/abs"); symlink("../../../secret", "/t/root/a/up"); symlink("/a/abs", "/t/root/chain"); symlink("/etc/e", "/t/root/a/moves/lib.so");
	symlink("loop", "/t/root/loop"); symlink("/etc/new", "/t/root/makes"); symlink("a", "/t/root/toa"); symlink("/", "/t/root/slash");
	mount("proc", "/t/root/proc", "proc", 0, 0);
	mount("m", "/t/root/mnt", "tmpfs", 0, 0);
	file("/t/root/mnt/m", "on the mount"); symlink("/secret", "/t/root/mnt/back"); symlink("m", "/t/root/mnt/near");
	root = open("/t/root", O_PATH | O_DIRECTORY | O_CLOEXEC);

	/* the struct and the flags: what is not known is refused */
	h->flags = O_RDONLY;
	CHECK(syscall(SYS_OPENAT2, root, "secret", h, 23) < 0 && errno == EINVAL, "a struct of 23 bytes: %s", strerror(errno));
	CHECK(syscall(SYS_OPENAT2, root, "secret", h, 0) < 0 && errno == EINVAL, "a struct of 0 bytes: %s", strerror(errno));
	fd = syscall(SYS_OPENAT2, root, "secret", h, 4096);
	CHECK(fd >= 0, "a longer struct with zeros: %s", strerror(errno)); close(fd);
	CHECK(syscall(SYS_OPENAT2, root, "secret", h, 4097) < 0 && errno == E2BIG, "more than a page: %s", strerror(errno));
	big[24] = 1;
	CHECK(syscall(SYS_OPENAT2, root, "secret", h, 32) < 0 && errno == E2BIG, "a field that is not known: %s", strerror(errno));
	big[24] = 0; big[4095] = 1;
	CHECK(syscall(SYS_OPENAT2, root, "secret", h, 4096) < 0 && errno == E2BIG, "a field that is not known, far: %s", strerror(errno));
	CHECK(syscall(SYS_OPENAT2, root, "secret", NULL, 24) < 0 && errno == EFAULT, "no struct: %s", strerror(errno));
	CHECK(syscall(SYS_OPENAT2, root, NULL, h, 24) < 0 && errno == EFAULT, "no path: %s", strerror(errno));
	FAILS(EINVAL, open2(root, "secret", O_RDONLY, 0, 0x20));		/* RESOLVE_CACHED (5.12): refused, as before it */
	FAILS(EINVAL, open2(root, "secret", O_RDONLY, 0, 1ull << 63));
	FAILS(EINVAL, open2(root, "secret", O_RDONLY, 0, BENEATH | IN_ROOT));
	FAILS(EINVAL, open2(root, "secret", 1ull << 40, 0, 0));
	FAILS(EINVAL, open2(root, "secret", 1 << 27, 0, 0));
	FAILS(EINVAL, open2(root, "secret", O_RDONLY, 0644, 0));
	FAILS(EINVAL, open2(root, "x", O_CREAT | O_WRONLY, 010644, 0));
	FAILS(EINVAL, open2(root, "x", O_CREAT | O_WRONLY, 1ull << 40, 0));
	FAILS(EINVAL, open2(root, "secret", O_PATH | O_RDWR, 0, 0));
	FAILS(EINVAL, open2(root, "secret", O_PATH | O_TRUNC, 0, IN_ROOT));
	FAILS(EINVAL, open2(root, ".", O_TMPFILE | O_RDONLY, 0600, 0));
	FAILS(EINVAL, open2(root, ".", (O_TMPFILE & ~O_DIRECTORY) | O_RDWR, 0600, 0));
	FAILS(EBADF, open2(99, "secret", O_RDONLY, 0, IN_ROOT));
	FAILS(ENOENT, open2(root, "", O_RDONLY, 0, IN_ROOT));
	fd = open("/t/secret", O_RDONLY);
	FAILS(ENOTDIR, open2(fd, "secret", O_RDONLY, 0, IN_ROOT));
	FAILS(ENOTDIR, open2(fd, "/", O_RDONLY, 0, IN_ROOT));
	close(fd);

	/* without RESOLVE_* it is openat, magic links too */
	SAYS("inside", root, "secret", 0);
	SAYS("OUTSIDE", root, "../secret", 0);
	SAYS("OUTSIDE", root, "a/abs", 0);
	SAYS("OUTSIDE", root, "proc/self/root/secret", 0);

	/* IN_ROOT: ".." and "/" are the folder's */
	SAYS("inside", root, "secret", IN_ROOT);
	SAYS("inside", root, "/secret", IN_ROOT);
	SAYS("inside", root, "../../secret", IN_ROOT);
	SAYS("inside", root, "/../a/../../../secret", IN_ROOT);
	SAYS("inside", root, "a/abs", IN_ROOT);
	SAYS("inside", root, "a/up", IN_ROOT);
	SAYS("inside", root, "chain", IN_ROOT);
	SAYS("inside", root, "slash/slash/../a/moves/../abs", IN_ROOT);
	SAYS("e of the root", root, "a/moves/lib.so", IN_ROOT);
	SAYS("inside", root, "mnt/../../../secret", IN_ROOT);
	SAYS("inside", root, "mnt/back", IN_ROOT);
	SAYS("Too many levels of symbolic links", root, "loop", IN_ROOT);
	for (int i = 0; i < 4; i++) {	/* the root itself, by its names */
		fd = open2(root, (const char *[]){ "/", "..", ".", "slash" }[i], O_PATH, 0, IN_ROOT);
		CHECK(fd >= 0 && !fstat(fd, &a) && !stat("/t/root", &b) && a.st_ino == b.st_ino && a.st_dev == b.st_dev, "the root's name %d: %ld", i, fd);
		close(fd);
	}
	CHECK(!chdir("/t/root/a"), "chdir");
	SAYS("f", AT_FDCWD, "/../f", IN_ROOT);		/* from the current folder too */
	SAYS("No such file or directory", AT_FDCWD, "abs", IN_ROOT);
	CHECK(!chdir("/"), "chdir");

	/* a link made in the root makes its file in the root */
	fd = open2(root, "makes", O_CREAT | O_WRONLY, 0600, IN_ROOT);
	CHECK(fd >= 0 && !fstat(fd, &a) && !stat("/t/root/etc/new", &b) && a.st_ino == b.st_ino && (a.st_mode & 07777) == 0600, "a file made through a link: %ld", fd);
	close(fd);
	CHECK(access("/etc/new", F_OK), "it was made outside");
	FAILS(EEXIST, open2(root, "makes", O_CREAT | O_EXCL | O_WRONLY, 0600, IN_ROOT));
	fd = open2(root, "/../toa", O_TMPFILE | O_RDWR, 0600, IN_ROOT);
	CHECK(fd >= 0, "O_TMPFILE: %s", strerror(-fd)); close(fd);

	/* /proc's magic links lead anywhere: refused, also in the middle of a path. Its plain ones are links as others */
	const char *magic[] = { "proc/self/root", "proc/self/cwd", "proc/self/exe", "proc/self/ns/mnt", "proc/self/root/secret", "proc/thread-self/root/t/secret", "/proc/1/cwd/secret" };
	for (unsigned i = 0; i < sizeof(magic) / sizeof(*magic); i++) {
		FAILS(EXDEV, open2(root, magic[i], O_RDONLY, 0, IN_ROOT));
		FAILS(EXDEV, open2(root, magic[i] + (*magic[i] == '/'), O_RDONLY, 0, BENEATH));
		FAILS(ELOOP, open2(root, magic[i], O_RDONLY, 0, NO_MAGICLINKS));
		FAILS(ELOOP, open2(root, magic[i], O_RDONLY, 0, IN_ROOT | NO_MAGICLINKS));
	}
	fd = open("/t/secret", O_RDONLY);
	sprintf(p, "proc/self/fd/%ld", fd);
	FAILS(EXDEV, open2(root, p, O_RDONLY, 0, IN_ROOT));
	FAILS(ELOOP, open2(root, p, O_RDONLY, 0, NO_MAGICLINKS));
	fd2 = open2(root, p, O_PATH | O_NOFOLLOW, 0, IN_ROOT);	/* the link, not where it leads */
	CHECK(fd2 >= 0, "%s: %s", p, strerror(-fd2)); close(fd2); close(fd);
	fd = open2(root, "proc/self/status", O_RDONLY, 0, IN_ROOT | NO_MAGICLINKS);
	CHECK(fd >= 0, "proc/self/status: %s", strerror(-fd)); close(fd);

	/* the other three */
	SAYS("inside", root, "a/../secret", BENEATH);
	SAYS("f", root, "toa/f", BENEATH);
	SAYS("Invalid cross-device link", root, "../secret", BENEATH);
	SAYS("Invalid cross-device link", root, "a/../../root/secret", BENEATH);
	SAYS("Invalid cross-device link", root, "/secret", BENEATH);
	SAYS("Invalid cross-device link", root, "a/abs", BENEATH);
	SAYS("Invalid cross-device link", root, "a/up", BENEATH);
	SAYS("Too many levels of symbolic links", root, "toa/f", NO_SYMLINKS);
	SAYS("Too many levels of symbolic links", root, "chain", NO_SYMLINKS);
	SAYS("f", root, "a/f", NO_SYMLINKS);
	SAYS("Invalid cross-device link", root, "mnt/m", NO_XDEV);
	SAYS("Invalid cross-device link", root, "mnt/../secret", IN_ROOT | NO_XDEV);
	fd = open("/t/root/mnt", O_PATH);
	SAYS("on the mount", fd, "near", NO_XDEV);
	SAYS("Invalid cross-device link", fd, "../secret", NO_XDEV);
	SAYS("Invalid cross-device link", fd, "back", NO_XDEV);
	SAYS("No such file or directory", fd, "back", IN_ROOT | NO_XDEV);
	close(fd);

	race(renames, "renames");
	race(mounts, "mounts");
	/* nothing of all this is still held: the mounts go */
	close(root);
	CHECK(!umount("/t/root/mnt"), "umount: %s", strerror(errno));
	CHECK(!umount("/t/root/proc"), "umount: %s", strerror(errno));
	CHECK(!umount("/t"), "umount: %s", strerror(errno));
	unlink("/secret");
	rmdir("/t");
	puts("openat2: looked at");
}

/* ---- Linux's own tests of the last two (fexcheck.sh) ---- */
static void linux_tests(void)
{
	static const char *const t[] = { "openat2_test", "resolve_test", "rename_attack_test", "map_fixed_noreplace" };
	char path[64], l[512];

	chdir("/tmp");	/* they make files where they are */
	for (unsigned i = 0; i < 4; i++) {
		int good = 0, not = 0, skip = 0, st, io[2];
		pid_t pid;
		FILE *f;

		sprintf(path, "/st/%s", t[i]);
		if (access(path, X_OK))
			continue;
		pipe(io);
		if (!(pid = fork())) {
			dup2(io[1], 1); dup2(io[1], 2); close(io[0]); close(io[1]);
			execl(path, path, NULL);
			_exit(99);
		}
		close(io[1]);
		f = fdopen(io[0], "r");
		while (f && fgets(l, sizeof(l), f)) {
			if (strstr(l, "# SKIP")) { skip++; printf("%s: %s", t[i], l); }
			else if (!strncmp(l, "ok ", 3)) good++;
			else if (!strncmp(l, "not ok", 6)) { not++; printf("%s: %s", t[i], l); }
			else if (strstr(l, "non-escapes") || strstr(l, "Bail out")) printf("%s: %s", t[i], l);
		}
		fclose(f);
		waitpid(pid, &st, 0);
		printf("Linux's %s: %d good, %d not, %d left out, exit %d\n", t[i], good, not, skip, WEXITSTATUS(st));
		CHECK(!not && WIFEXITED(st) && (WEXITSTATUS(st) == 0 || (skip && WEXITSTATUS(st) == 4)), "%s", t[i]);
	}
}

int main(void)
{
	int init = getpid() == 1, cpuid, nor, oa;
	char *a;

	if (init) {
		mkdir("/proc", 0755); mount("proc", "/proc", "proc", 0, 0); mkdir("/dev", 0755); mount("devtmpfs", "/dev", "devtmpfs", 0, 0);
		mkdir("/tmp", 01777); mount("tmp", "/tmp", "tmpfs", 0, 0); mkdir("/etc", 0755);
		int c = open("/dev/console", O_RDWR); if (c >= 0) { dup2(c, 0); dup2(c, 1); dup2(c, 2); }
	}
	setvbuf(stdout, NULL, _IONBF, 0);
	cpuid = !!(getauxval(AT_HWCAP) & 1 << 11);
	a = mmap(NULL, P, PROT_READ, ANON, -1, 0);
	nor = map_at(a, P, ANON | NOREPLACE) == -EEXIST;
	oa = !(syscall(SYS_OPENAT2, -1, NULL, NULL, 0) < 0 && errno == ENOSYS);
	printf("\nHWCAP_CPUID %d, MAP_FIXED_NOREPLACE %d, openat2 %d\n", cpuid, nor, oa);
	if (!cpuid && !nor && !oa)
		puts("NONE HERE");
	else {
		CHECK(cpuid && nor && oa, "not all three");
		if (cpuid)
			id_registers();
		if (nor)
			noreplace();
		if (oa) {
			unshare(CLONE_NEWNS);
			mount("none", "/", NULL, MS_REC | MS_PRIVATE, NULL);
			openat2_call();
		}
		linux_tests();
		puts(bad ? "NOT AS IT SHOULD" : "ALL AS IN LINUX");
	}
	if (init) {
		sync();
		reboot(RB_POWER_OFF);
	}
	return !!bad;
}
