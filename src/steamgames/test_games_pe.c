// test_games_pe.c: quest1_games_pe.h: a piece of a .dll becomes a mapping of an aligned copy with the same bytes, q1-sndsim finds the module
// by it, and whatever is not such a piece is read as before. Exits 0 when every check passes. Built and run by tests/test_native.py, on Linux.
#define _GNU_SOURCE
#define PE_FREE 0 // on whatever disk the test runs
#include "quest1_games_pe.h"
#include "quest1_sndsim.h"

#define PIECE (300 * 1024 + 700) // not whole pages: its end is read
#define AT 1024

static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

static char home[] = "/tmp/q1pe.XXXXXX";

static int file(const char *name, const char *magic, unsigned seed)
{
	char p[128];
	snprintf(p, sizeof(p), "%s/%s", home, name);
	const int fd = open(p, O_RDWR | O_CREAT | O_TRUNC, 0600);
	static unsigned char b[AT + PIECE + 5000];
	for (size_t i = 0; i < sizeof(b); i++)
		b[i] = (unsigned char)((i * 2654435761u + seed) >> 13);
	memcpy(b, magic, 2);
	return fd >= 0 && write(fd, b, sizeof(b)) == (ssize_t)sizeof(b) ? fd : -1;
}

static char *memory(size_t n)
{
	char *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	return p == MAP_FAILED ? NULL : p;
}

//! Reads the piece as Wine does. Are the bytes the file's?
static bool same(int fd, char *to, size_t n, off_t at)
{
	static char want[PIECE + AT];
	return pe_pread(fd, to, n, at) == (ssize_t)n && pe_read(fd, want, n, at) == (ssize_t)n && !memcmp(to, want, n);
}

//! Does q1-sndsim take the memory at `p` for a piece of the file, by its name in /proc/PID/maps?
static bool found(const void *p, int fd)
{
	struct stat s;
	char line[1024];
	bool yes = false;
	FILE *f = fopen("/proc/self/maps", "re");
	if (!f || fstat(fd, &s))
		return false;
	const unsigned long inode = (unsigned long)s.st_ino;
	while (fgets(line, sizeof(line), f)) {
		unsigned long a, b;
		char name[512];
		if (sscanf(line, "%lx-%lx %*s %*s %*s %*s %511[^\n]", &a, &b, name) == 3 && (uintptr_t)p >= a && (uintptr_t)p < b)
			yes = sndsim_is_cached(name, &inode, 1);
	}
	fclose(f);
	return yes;
}

static int copies(void)
{
	const int dir = pe_folder();
	DIR *d = fdopendir(dir);
	int n = 0;
	for (struct dirent *e; d && (e = readdir(d));)
		n += strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
	if (d)
		closedir(d);
	return n;
}

int main(void)
{
	if (!mkdtemp(home) || setenv("HOME", home, 1))
		return 2;
	unsetenv("QUEST1_PE_MAP");
	const int fd = file("phonon.dll", "MZ", 1), other = file("data.bin", "XX", 2);
	const size_t room = (PIECE + PE_PAGE) & ~(size_t)(PE_PAGE - 1);
	char *p = memory(room), *q = memory(room), *r = memory(room);
	if (fd < 0 || other < 0 || !p || !q || !r)
		return 2;

	CHECK(same(fd, p, PIECE, AT) && found(p, fd) && copies() == 1);
	CHECK(same(fd, q, PIECE, AT) && found(q, fd) && copies() == 1); // the copy is used again
	p[5000] ^= 0x55; // a relocation: this process's own, not the copy's and not the file's
	CHECK(same(fd, r, PIECE, AT) && p[5000] != q[5000] && q[5000] == r[5000]);

	// read as before: from a page's start in the file, a small piece, another kind of file, to a place inside a page, switched off
	char *s = memory(room + PE_PAGE);
	CHECK(same(fd, s, PIECE - PE_PAGE, PE_PAGE) && !found(s, fd));
	CHECK(same(fd, s, 100000, AT) && !found(s, fd));
	CHECK(same(other, s, PIECE, AT) && !found(s, other));
	CHECK(same(fd, s + 16, PIECE, AT) && !found(s + 16, fd));
	setenv("QUEST1_PE_MAP", "0", 1);
	CHECK(same(fd, s, PIECE, AT) && !found(s, fd));
	unsetenv("QUEST1_PE_MAP");
	CHECK(copies() == 1);

	// memory of a file, or shared, is never mapped over
	char *t = mmap(NULL, room, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	CHECK(t != MAP_FAILED && same(fd, t, PIECE, AT) && !found(t, fd));
	// and past the end of the file it is the plain read's answer
	CHECK(pe_pread(fd, s, PIECE, AT + 6000) == PIECE - 1000 && !found(s, fd));

	// the game is updated: a copy of the new state, and the earlier one is gone
	CHECK(file("phonon.dll", "MZ", 3) >= 0);
	CHECK(same(fd, s, PIECE, AT) && found(s, fd) && copies() == 1);

	char c[160];
	snprintf(c, sizeof(c), "rm -rf %s", home);
	if (system(c))
		return 2;
	if (!fails)
		printf("ok\n");
	return fails != 0;
}
