/* guest_a32_test.c: the routines of guest_a32.S against plain ones, as a 32-bit program of its own (no C library): tests/test_encore_a32.py
 * builds it with clang and runs it with qemu-arm. It says the line that failed; 0: all is well.
 * SPDX-License-Identifier: GPL-3.0-or-later */
typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;

void *memcpy(void *, const void *, u32), *memmove(void *, const void *, u32), *memset(void *, int, u32);
void aeabi_memset(void *, u32, int), aeabi_memclr(void *, u32);
int memcmp(const void *, const void *, u32), pthread_mutex_lock(u32 *), pthread_mutex_unlock(u32 *), pthread_setspecific(u32, u32);
u32 strlen(const char *), pthread_self(void), gettid(void), pthread_getspecific(u32);
int toupper(int), tolower(int);
void qsort(void *, u32, u32, int (*)(const void *, const void *));
void *bsearch(const void *, const void *, u32, u32, int (*)(const void *, const void *));
u32 towupper(u32), towlower(u32);
float floorf(float), ceilf(float);
double floor(double), ceil(double);
extern u32 test_keys[256]; /* guest_a32.cpp puts the engine's table there: the test's build does with it as with a symbol */

/* What stands at the end of a routine that goes on to the engine: its number */
u32 engine_asked;

static long sys(long n, long a, long b, long c)
{
	register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c, r7 __asm__("r7") = n;
	__asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
	return r0;
}
static _Noreturn void leave(int code) { for (;;) sys(248, code, 0, 0); }
static void wrong(const char *what, int l)
{
	char m[12] = "         \n";
	for (int i = 0; i < 4; i++) m[i] = what[i];
	for (int i = 8; i > 4; i--, l /= 10) m[i] = '0' + l % 10;
	sys(4, 1, (long)m, 10);
	leave(1);
}
#define CHECK(c) ((c) ? (void)0 : wrong("line", __LINE__))

static u8 a[4096 + 64], b[4096 + 64], c[4096 + 64];
static u32 seed = 1;
static u32 any(void) { return seed = seed * 1103515245 + 12345, seed >> 8; }
static void same(int line) { for (u32 i = 0; i < sizeof b; i++) if (b[i] != c[i]) wrong("same", line); }

/* numbers compared by what they are made of: no library here to compare them with */
static u32 bits(float f) { return (union { float f; u32 u; }){f}.u; }
static u64 wide(double d) { return (union { double d; u64 u; }){d}.u; }

static __attribute__((aligned(16))) struct { u32 page[1024]; struct { u64 count, value; } keys[256]; } self;
static u32 tls[8];

/* a number of four bytes, wherever it stands; how often it was asked */
static u32 asked;
static u32 number(const void *p) { const u8 *b = p; return b[0] | b[1] << 8 | b[2] << 16 | (u32)b[3] << 24; }
static int order(const void *x, const void *y) { asked++; const u32 p = number(x), q = number(y); return p < q ? -1 : p > q; }

static void sorting(void)
{
	static const u32 counts[] = {0, 1, 2, 3, 11, 12, 13, 14, 40, 100, 500};
	for (u32 k = 0; k < sizeof counts / 4; k++)
		for (u32 size = 4; size < 9; size++)
			for (u32 kind = 0; kind < 6; kind++) {
				const u32 n = counts[k];
				u32 sum = 0, after = 0;
				if (n * size + 2 > sizeof b) continue;
				for (u32 i = 0; i < sizeof b; i++) b[i] = 0x55;
				for (u32 i = 0; i < n; i++) {
					/* any, few that differ, in order, in the other order, all the same, up then down */
					const u32 v = kind == 0 ? any() : kind == 1 ? any() % 5 : kind == 2 ? i : kind == 3 ? n - i : kind == 4 ? 7 : i < n / 2 ? i : n - i;
					for (u32 j = 0; j < size; j++) b[1 + i * size + j] = j < 4 ? v >> 8 * j : v ^ j; /* what goes with it */
					sum += v * v;
				}
				asked = 0;
				qsort(b + 1, n, size, order);
				CHECK(asked <= 40 * n + 10);
				for (u32 i = 0; i < n; i++) {
					const u8 *p = b + 1 + i * size;
					const u32 v = number(p);
					after += v * v;
					CHECK(!i || number(p - size) <= v);
					for (u32 j = 4; j < size; j++) CHECK(p[j] == (u8)(v ^ j));
					const u8 *found = bsearch(p, b + 1, n, size, order);
					CHECK(found && number(found) == v && !((u32)(found - b - 1) % size));
				}
				CHECK(sum == after && b[0] == 0x55 && b[1 + n * size] == 0x55);
				const u32 none = 0xfffffff0;
				CHECK(!bsearch(&none, b + 1, n, size, order));
			}
}

void test(void)
{
	sorting();
	for (u32 i = 0; i < sizeof a; i++) a[i] = any();
	static const u32 sizes[] = {0, 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 47, 63, 64, 65, 95, 127, 128, 129, 200, 255, 256, 1000, 4096};
	for (u32 k = 0; k < sizeof sizes / 4; k++)
		for (u32 at = 0; at < 9; at++)
			for (u32 to = 0; to < 9; to++) {
				const u32 n = sizes[k];
				for (u32 i = 0; i < sizeof b; i++) b[i] = c[i] = 0x55;
				for (u32 i = 0; i < n; i++) c[to + i] = a[at + i];
				CHECK(memcpy(b + to, a + at, n) == b + to);
				same(__LINE__);
				CHECK(!memcmp(b + to, a + at, n));
				if (n) {
					const u32 i = any() % n;
					b[to + i] ^= 1 + any() % 255;
					CHECK((memcmp(b + to, a + at, n) > 0) == (b[to + i] > a[at + i]) && memcmp(b + to, a + at, n));
					b[to + i] = c[to + i];
					/* down over itself: the same memory, `at` bytes lower */
					if (at) {
						for (u32 j = 0; j + at < n; j++) c[to + j] = c[to + j + at];
						if (n > at) CHECK(memmove(b + to, b + to + at, n - at) == b + to);
						same(__LINE__);
					}
				}
				if (at < 3) {
					const int v = any() & 0xff;
					for (u32 i = 0; i < n; i++) c[to + i] = v;
					CHECK(at || memset(b + to, v | 0x700, n) == b + to);
					if (at == 1) aeabi_memset(b + to, n, v);
					if (at == 2) { for (u32 i = 0; i < n; i++) c[to + i] = 0; aeabi_memclr(b + to, n); }
					same(__LINE__);
				}
			}
	/* up over itself: the engine's */
	engine_asked = 0;
	memmove(b + 1, b, 100);
	CHECK(engine_asked == 1);
	memmove(b, b + 100, 100);
	memmove(b + 100, b, 100);
	CHECK(engine_asked == 1);

	for (u32 at = 0; at < 9; at++)
		for (u32 n = 0; n < 70; n++) {
			for (u32 i = 0; i < 100; i++) b[i] = i == at + n ? 0 : 1 + any() % 255;
			if (n > 3) b[at + n - 1] = 0x80, b[at + n - 2] = 0x01;
			CHECK(strlen((char *)b + at) == n);
		}

	for (int i = -1; i < 256; i++) {
		CHECK(toupper(i) == (i >= 'a' && i <= 'z' ? i - 32 : i) && tolower(i) == (i >= 'A' && i <= 'Z' ? i + 32 : i));
		engine_asked = 0;
		const u32 up = towupper(i), low = towlower(i);
		CHECK(i >= 0 && i < 128 ? !engine_asked && up == (u32)toupper(i) && low == (u32)tolower(i) : engine_asked == 2);
	}

	for (u32 i = 0; i < 1024; i++) self.page[i] = 0xdeadbeef;
	const u32 me = 0x00070000;
	self.page[0xff0 / 4] = me;
	self.page[0xff4 / 4] = 4242;
	tls[1] = (u32)&self;
	CHECK(!sys(0xf0005, (long)tls, 0, 0));
	CHECK(pthread_self() == (u32)&self && gettid() == 4242);

	engine_asked = 0;
	for (u32 type = 0; type < 3; type++) {
		u32 m = type << 14;
		CHECK(!pthread_mutex_lock(&m) && m == (type << 14 | me | 1));
		if (type == 1) {
			CHECK(!pthread_mutex_lock(&m) && !pthread_mutex_lock(&m) && m == (0x4000 | me | 1 | 8));
			CHECK(!pthread_mutex_unlock(&m) && !pthread_mutex_unlock(&m) && m == (0x4000 | me | 1));
		}
		CHECK(!engine_asked);
		/* held already, by its owner or by another: asked, and left as it is */
		const u32 held = m;
		if (type != 1) pthread_mutex_lock(&m), CHECK(engine_asked == 1 && m == held);
		m = (held & 0xffff) | 0x90000;
		engine_asked = 0, pthread_mutex_lock(&m), CHECK(engine_asked == 1 && m == ((held & 0xffff) | 0x90000));
		if (type) engine_asked = 0, pthread_mutex_unlock(&m), CHECK(engine_asked == 1);
		m = held;
		engine_asked = 0, CHECK(!pthread_mutex_unlock(&m) && m == type << 14 && !engine_asked);
		/* free already; and one that somebody waits for */
		pthread_mutex_unlock(&m), CHECK(engine_asked == 1 && m == type << 14);
		m = held + 1;
		engine_asked = 0, pthread_mutex_unlock(&m), CHECK(engine_asked == 1 && m == held + 1);
		engine_asked = 0;
	}
	static const u32 odd[] = {0xffff, 0xc000, 0x2000, 0x4000 | 0x1ffc | 0x70001};
	for (u32 i = 0; i < 4; i++) {
		u32 m = odd[i];
		engine_asked = 0, pthread_mutex_lock(&m), CHECK(engine_asked == 1 && m == odd[i]);
	}
	engine_asked = 0, pthread_mutex_lock(0), pthread_mutex_unlock(0), CHECK(engine_asked == 2);

	CHECK(pthread_setspecific(3, 77) == 22 && pthread_setspecific(256, 1) == 22 && !pthread_getspecific(1000));
	test_keys[3] = 5;
	CHECK(!pthread_setspecific(3, 77) && pthread_getspecific(3) == 77 && self.keys[3].count == 5 && self.keys[3].value == 77);
	test_keys[3] = 7; /* deleted and made again: nothing in it */
	CHECK(!pthread_getspecific(3) && !self.keys[3].value);

	CHECK(bits(floorf(-1.5f)) == bits(-2) && bits(floorf(1.5f)) == bits(1) && bits(floorf(3)) == bits(3));
	CHECK(bits(ceilf(1.25f)) == bits(2) && bits(ceilf(-1.25f)) == bits(-1));
	CHECK(wide(floor(-1e10 - 0.5)) == wide(-1e10 - 1) && wide(ceil(1e10 + 0.5)) == wide(1e10 + 1));
	leave(0);
}
