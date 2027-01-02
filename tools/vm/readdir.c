// readdir.c: folders of many files read while files come and go in them, as init of a virtual machine (readdir.sh).
// Built and run by readdir.sh. /dev/sda, sdb: ext4 with folders' indexes, blocks of 4 and of 1 KB (an index of two levels sooner); sdc: without indexes.
//   1. what a reading gives: every file that is there all along, once; none twice; from a kept position (telldir), exactly what came after it.
//      The changes and the sizes asked for are made up from a fixed seed: every name and position given goes into one number, the same with any
//      kernel whose order is Linux' own (readdir.sh knows it).
//      One folder has names of the very same hash in blocks of three names: those of one hash end up in two blocks.
//   2. the same, from two threads, while two others add and remove files and the kernel gives back what it can. No memory is lost by it.
//   3. how long a reading takes beside one of the same names without an index. "q1full=N" on the command line: N files, each made after a reading.
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

struct entry {
	uint64_t ino;
	int64_t off;
	uint16_t len;
	uint8_t type;
	char name[];
};

static void die(const char *what, const char *more)
{
	printf("WRONG: %s %s (%s)\n", what, more, strerror(errno));
	fflush(stdout);
	sync();
	reboot(RB_AUTOBOOT);
	for (;;)
		pause();
}

static uint32_t rnd(uint32_t *s)
{
	*s ^= *s << 13, *s ^= *s >> 17, *s ^= *s << 5;
	return *s;
}

// name K: its number, then as many letters as its number says (up to 255 in all)
static void name_of(char *out, int k)
{
	uint32_t s = k * 2654435761u + 1;
	const int n = sprintf(out, "%d", k), kind = rnd(&s) % 20;
	const int len = kind == 0 ? 255 : kind < 3 ? n : n + 1 + (int)(rnd(&s) % 40);
	for (int i = n; i < len; i++)
		out[i] = i == n ? '_' : (char)(rnd(&s) % 9 ? 'a' + rnd(&s) % 26 : 0xc0 + rnd(&s) % 60);  // (above 127 too: the hash has a sign)
	out[len] = 0;
}

// Names of one hash (its first half, that the blocks of a folder are split by), two by two: found by trying, as ext4 hashes them (half MD4, mkfs's seed).
#define ALIKE 32
static int alike[ALIKE];

static void long_name(char *out, const char *kind, int number)
{
	const int n = sprintf(out, "%s%d_", kind, number);
	memset(out + n, 'x', 250 - n), out[250] = 0;
}

static uint32_t rol(uint32_t v, int n)
{
	return v << n | v >> (32 - n);
}

static uint32_t hash_of(const char *name)
{
	static const uint32_t seed[4] = {0xa4e90c5b, 0x534a1f6d, 0x6f3f1e9c, 0x107a2b1f};  // (readdir.sh's hash_seed, as the kernel reads its bytes)
	static const uint8_t order[3][8] = {{0, 1, 2, 3, 4, 5, 6, 7}, {1, 3, 5, 7, 0, 2, 4, 6}, {3, 7, 2, 6, 1, 5, 0, 4}},
			     turn[3][4] = {{3, 7, 11, 19}, {3, 5, 9, 13}, {3, 9, 11, 15}};
	static const uint32_t more[3] = {0, 013240474631, 015666365641};
	uint32_t buf[4], in[8];
	memcpy(buf, seed, sizeof(buf));
	for (int len = strlen(name); len > 0; len -= 32, name += 32) {
		const uint32_t pad = (len | len << 8) * 0x10001u;
		for (int w = 0; w < 8; w++) {
			in[w] = pad;
			for (int b = 4 * w; b < 4 * w + 4 && b < len; b++)
				in[w] = in[w] << 8 | (uint8_t)name[b];
		}
		uint32_t v[4] = {buf[0], buf[1], buf[2], buf[3]};
		for (int k = 0; k < 24; k++) {
			uint32_t *a = &v[-k & 3];
			const uint32_t x = v[(1 - k) & 3], y = v[(2 - k) & 3], z = v[(3 - k) & 3];
			const uint32_t f = k < 8 ? z ^ (x & (y ^ z)) : k < 16 ? (x & y) + ((x ^ y) & z) : x ^ y ^ z;
			*a = rol(*a + f + in[order[k / 8][k % 8]] + more[k / 8], turn[k / 8][k % 4]);
		}
		for (int i = 0; i < 4; i++)
			buf[i] += v[i];
	}
	return buf[1] & ~1u;
}

static int by_hash(const void *a, const void *b)
{
	const uint64_t x = *(uint64_t *)a, y = *(uint64_t *)b;
	return x < y ? -1 : x > y;
}

static void find_alike(void)
{
	enum { TRIED = 1 << 19 };
	uint64_t *all = malloc(TRIED * sizeof(*all));
	char name[256];
	int n = 0;
	for (int i = 0; i < TRIED; i++)
		long_name(name, "a", i), all[i] = (uint64_t)hash_of(name) << 32 | i;
	qsort(all, TRIED, sizeof(*all), by_hash);
	for (int i = 1; i < TRIED && n < ALIKE / 2; i++)
		if (all[i] >> 32 == all[i - 1] >> 32)
			alike[n] = (uint32_t)all[i - 1], alike[ALIKE / 2 + n++] = (uint32_t)all[i];
	if (n < ALIKE / 2)
		die("too few names of one hash", "");
	free(all);
}

// (each ninth name of a folder "alike" is one of those, and the others are as long; the second of two comes long after the first)
static __thread int with_alike;
static void name_in(char *out, int k)
{
	if (with_alike)
		long_name(out, k % 9 || k / 9 >= ALIKE ? "" : "a", k % 9 || k / 9 >= ALIKE ? k : alike[k / 9]);
	else
		name_of(out, k);
}

static int number_of(const char *name)
{
	if (name[0] != 'a')
		return atoi(name);
	for (int k = 0; k < ALIKE; k++)
		if (alike[k] == atoi(name + 1))
			return 9 * k;
	return -1;
}

struct folder {
	char path[32], file[32];
	int fd, stay, all;  // names 0 .. stay-1 are never touched, stay .. all-1 come and go
	uint8_t *there;
};

static void add(struct folder *f, int k)
{
	char name[256];
	name_in(name, k);
	if (linkat(AT_FDCWD, f->file, f->fd, name, 0))
		die("link", name);
	f->there[k] = 1;
}

static void drop(struct folder *f, int k)
{
	char name[256];
	name_in(name, k);
	if (unlinkat(f->fd, name, 0))
		die("unlink", name);
	f->there[k] = 0;
}

static void folder_open(struct folder *f, const char *disk, const char *name, int stay, int all)
{
	snprintf(f->path, sizeof(f->path), "/%s/%s", disk, name);
	snprintf(f->file, sizeof(f->file), "/%s/file", disk);
	close(open(f->file, O_CREAT | O_WRONLY, 0644));
	if (mkdir(f->path, 0755) || (f->fd = open(f->path, O_RDONLY | O_DIRECTORY)) < 0)
		die("mkdir", f->path);
	f->stay = stay, f->all = all, f->there = calloc(all, 1);
	for (int k = 0; k < stay; k++)
		add(f, k);
}

static void change(struct folder *f, uint32_t *s, int times)
{
	while (times--) {
		const int k = f->stay + rnd(s) % (f->all - f->stay);
		const int to = f->stay + rnd(s) % (f->all - f->stay);
		if (!f->there[k])
			add(f, k);
		else if (rnd(s) % 4 || f->there[to])
			drop(f, k);
		else {  // a new name in the same folder
			char a[256], b[256];
			name_in(a, k), name_in(b, to);
			if (renameat(f->fd, a, f->fd, b))
				die("rename", b);
			f->there[k] = 0, f->there[to] = 1;
		}
	}
}

static uint64_t trace = 14695981039346656037ull;
static unsigned long readings, entries;
static void note(const void *p, int n)
{
	for (const uint8_t *b = p; n--; b++)
		trace = (trace ^ *b) * 1099511628211ull;
}

// One reading to the end from where FD stands; SEEN counts the names. CHANGES: at most so many between two calls.
// KEPT: a position to keep, that of the entry number KEPT->at; the names after it are in KEPT->after.
struct kept {
	int at;
	int64_t off;
	uint8_t *after;
};
static void reading(struct folder *f, int fd, uint8_t *seen, uint32_t *s, int changes, struct kept *kept, int traced)
{
	static __thread char buf[32768] __attribute__((aligned(8)));
	int n = 0, got;
	int64_t last = -1;
	memset(seen, 0, f->all);
	if (kept)
		kept->off = -1, memset(kept->after, 0, f->all);
	for (;;) {
		// (a buffer of glibc's size, or of a few names: a stop in the middle of a block)
		got = syscall(SYS_getdents64, fd, buf, rnd(s) % 3 ? 300 + rnd(s) % 3000 : sizeof(buf));
		if (got < 0)
			die("getdents64", f->path);
		if (!got)
			break;
		for (int i = 0; i < got;) {
			const struct entry *e = (void *)(buf + i);
			i += e->len;
			if (traced)
				note(e->name, strlen(e->name)), note(&e->off, sizeof(e->off));
			if (e->off < last)
				die("a position goes back at", e->name);
			last = e->off, n++;
			if (kept && n == kept->at)
				kept->off = e->off;
			if (e->name[0] == '.')
				continue;
			char want[256];
			const int k = number_of(e->name);
			if (k < 0 || k >= f->all || (name_in(want, k), strcmp(want, e->name)))
				die("a name that was never there:", e->name);
			if (seen[k]++)
				die("given twice:", e->name);
			if (kept && kept->off >= 0 && n > kept->at)
				kept->after[k] = 1;
		}
		if (changes)
			change(f, s, rnd(s) % (changes + 1));
	}
	for (int k = 0; k < f->stay; k++)
		if (!seen[k]) {
			char name[256];
			name_in(name, k);
			die("never given:", name);
		}
	__sync_fetch_and_add(&readings, 1), __sync_fetch_and_add(&entries, n);
}

static void what_a_reading_gives(const char *disk, int size, int rounds, uint32_t seed, int also_alike)
{
	with_alike = also_alike;
	struct folder f;
	uint8_t *seen = malloc(2 * size), *again = malloc(2 * size);
	struct kept kept = {.after = malloc(2 * size)};
	char name[16];
	snprintf(name, sizeof(name), "d%d", size);
	folder_open(&f, disk, name, size, 2 * size);
	if (also_alike) {  // (the hash is the kernel's: a reading from it begins with one of the two)
		char first[600] __attribute__((aligned(8)));
		lseek(f.fd, (int64_t)(hash_of((name_in(first, 0), first)) >> 1) << 32, SEEK_SET);
		if (syscall(SYS_getdents64, f.fd, first, sizeof(first)) <= 0 || number_of(((struct entry *)first)->name) % (9 * ALIKE / 2))
			die("not the kernel's hash:", first);
		lseek(f.fd, 0, SEEK_SET);
	}
	for (int r = 0; r < rounds; r++) {
		const int fd = open(f.path, O_RDONLY | O_DIRECTORY);
		kept.at = 1 + rnd(&seed) % (size + 2);
		reading(&f, fd, seen, &seed, r % 4 ? 1 << (rnd(&seed) % 9) : 0, &kept, 1);
		change(&f, &seed, 50);
		if (kept.off >= 0) {
			lseek(fd, kept.off, SEEK_SET);
			// (what comes before that position is not given, nor missed: only the names after it count)
			const int stay = f.stay;
			f.stay = 0;
			reading(&f, fd, again, &seed, 0, NULL, 1);
			f.stay = stay;
			for (int k = 0; k < stay; k++)
				if (again[k] != kept.after[k])
					die("from a kept position:", again[k] ? "a name from before it" : "a name is missed");
		}
		lseek(fd, 0, SEEK_SET);
		reading(&f, fd, seen, &seed, 0, NULL, 1);
		for (int k = 0; k < f.all; k++)
			if (seen[k] != f.there[k])
				die("nothing changes, and a name", seen[k] ? "too many" : "is missed");
		close(fd);
	}
	// as rm -rf: what was given is removed, and the reading goes on
	char buf[2048] __attribute__((aligned(8)));
	for (int got; (got = syscall(SYS_getdents64, f.fd, buf, sizeof(buf))) > 0;)
		for (int i = 0; i < got; i += ((struct entry *)(buf + i))->len) {
			const char *e = ((struct entry *)(buf + i))->name;
			if (e[0] != '.' && unlinkat(f.fd, e, 0))
				die("unlink", e);
		}
	close(f.fd);
	if (rmdir(f.path))
		die("a file is left after all were removed in", f.path);
	free(f.there), free(seen), free(again), free(kept.after);
	with_alike = 0;
}

// What the kernel keeps in case it is of use (2: not the files' contents), dropped; the memory free then, KB
static long give_back(const char *what)
{
	char text[256] = "";
	long kb = 0;
	int f = open("/proc/sys/vm/drop_caches", O_WRONLY);
	if (write(f, what, 1) != 1)
		die("drop_caches", what);
	close(f), f = open("/proc/meminfo", O_RDONLY);
	read(f, text, sizeof(text) - 1), close(f);
	sscanf(strstr(text, "MemFree:"), "MemFree: %ld", &kb);
	return kb;
}

static struct folder shared[2];
static volatile int over;
static void *changer(void *arg)
{
	struct folder *f = &shared[(long)arg];
	uint32_t s = 77 + (long)arg;
	while (!over) {
		change(f, &s, 1);
		if (!(rnd(&s) % 4096))
			give_back("2");
	}
	return NULL;
}

static void *reader(void *arg)
{
	// (what the other thread does to there[] does not matter here: only names 0 .. stay-1 are counted on)
	struct folder *f = &shared[(long)arg % 2];
	uint32_t s = 99 + (long)arg;
	uint8_t *seen = malloc(f->all);
	while (!over) {
		const int fd = open(f->path, O_RDONLY | O_DIRECTORY);
		reading(f, fd, seen, &s, 0, NULL, 0);
		close(fd);
	}
	return NULL;
}

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static int read_whole(const char *path)
{
	static char buf[32768] __attribute__((aligned(8)));
	const int fd = open(path, O_RDONLY | O_DIRECTORY);
	int n = 0;
	for (int got; (got = syscall(SYS_getdents64, fd, buf, sizeof(buf))) > 0;)
		for (int i = 0; i < got; i += ((struct entry *)(buf + i))->len)
			n++;
	close(fd);
	return n;
}

// N files made in PATH as Steam does: before each, READ of the whole folder; seconds
static double fill(const char *path, int n, int read)
{
	const double t = now();
	mkdir(path, 0755);
	for (int k = 0; k < n; k++) {
		char name[96];
		if (read && read_whole(path) != k + 2)
			die("names missed in", path);
		snprintf(name, sizeof(name), "%s/Item_%d.xnb", path, k);
		const int fd = open(name, O_CREAT | O_WRONLY | O_EXCL, 0644);
		if (fd < 0)
			die("create", name);
		close(fd);
	}
	return now() - t;
}

static double per_entry(const char *path, int n)
{
	double best = 1e9;
	read_whole(path);
	for (int i = 0; i < 10; i++) {
		const double t = now();
		if (read_whole(path) != n + 2)
			die("names missed in", path);
		if (now() - t < best)
			best = now() - t;
	}
	return best / n * 1e9;
}

int main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	mkdir("/dev", 0755), mount("dev", "/dev", "devtmpfs", 0, "");
	mkdir("/proc", 0755), mount("proc", "/proc", "proc", 0, "");
	const int con = open("/dev/console", O_RDWR);
	dup2(con, 0), dup2(con, 1), dup2(con, 2);
	const char *disks[] = {"sda", "sdb", "sdc"};
	for (int i = 0; i < 3; i++) {
		char dev[16], dir[16];
		snprintf(dev, sizeof(dev), "/dev/%s", disks[i]), snprintf(dir, sizeof(dir), "/%s", disks[i]);
		mkdir(dir, 0755);
		for (int t = 0; mount(dev, dir, "ext4", MS_NOATIME, "") && t < 50; t++)
			usleep(100000);
		if (access(strcat(dir, "/lost+found"), F_OK))
			die("mount", dev);
	}
	const char *full = getenv("q1full");
	const int n = full ? atoi(full) : 12800;
	if (full && !getenv("q1only"))
		printf("FULL %d files, each made after a reading: %.1f s\n", n, fill("/sda/full", n, 1));
	fill("/sda/many", n, 0), fill("/sdc/many", n, 0);
	const double with = per_entry("/sda/many", n), without = per_entry("/sdc/many", n);
	printf("READING %d files: %.0f ns each, %.0f without an index, %.2f times\n", n, with, without, with / without);
	if (!full) {
		static const int sizes[] = {5, 60, 200, 1000, 6000};
		for (int d = 0; d < 2; d++)
			for (unsigned i = 0; i < sizeof(sizes) / sizeof(*sizes); i++)
				what_a_reading_gives(disks[d], sizes[i], sizes[i] > 1000 ? 12 : 60, 1 + d * 100 + i, 0);
		find_alike();
		what_a_reading_gives("sdb", 300, 60, 1000, 1);
		printf("GIVEN %lu readings, %lu names: %016llx\n", readings, entries, (unsigned long long)trace);
		pthread_t t[4];
		readings = entries = 0;
		for (long i = 0; i < 2; i++)
			folder_open(&shared[i], disks[i], "shared", 1500, 4000), pthread_create(&t[i], NULL, changer, (void *)i);
		for (long i = 0; i < 2; i++)
			pthread_create(&t[2 + i], NULL, reader, (void *)i);
		sleep(3);
		const long before = give_back("3");
		sleep(20), over = 1;
		for (int i = 0; i < 4; i++)
			pthread_join(t[i], NULL);
		const long lost = before - give_back("3");
		printf("BESIDE CHANGES %lu readings, %lu names, %ld KB fewer\n", readings, entries, lost);
		if (lost > 20000)
			die("memory that nothing gives back", "");
	}
	for (int i = 0; i < 3; i++) {
		char dir[16];
		snprintf(dir, sizeof(dir), "/%s", disks[i]);
		if (i < 2 && !full)
			close(shared[i].fd);
		if (umount(dir))
			die("umount", dir);
	}
	printf("EVERY NAME ONCE\n");
	reboot(RB_AUTOBOOT);
	return 0;
}
