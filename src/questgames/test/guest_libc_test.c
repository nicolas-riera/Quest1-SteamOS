// A library as a game's own, for 64 or 32 bits: it calls what the engine did not have of Android's C library (patches/69-more-of-bionic.patch).
// tools/vm/gamecalls.sh runs it in the engine. Without the patch the first call ends it.
// SPDX-License-Identifier: GPL-3.0-or-later
typedef unsigned long size;
typedef long ssize;
typedef unsigned u32;
int printf(const char*, ...), memcmp(const void*, const void*, size), *__errno(void);
int __fpclassify(double), __fpclassifyd(double), __fpclassifyf(float), isnormal(double), __isnormalf(float), isfinite(double), isfinitef(float);
int __signbit(double), __signbitf(float);
int __fpclassifyl(long double), __isfinitel(long double), __isinfl(long double), __isnanl(long double), __isnormall(long double), __signbitl(long double);
int socket(int, int, int), bind(int, const void*, u32), getsockname(int, void*, u32*);
ssize __sendto_chk(int, const void*, size, size, int, const void*, u32), __recvfrom_chk(int, void*, size, size, int, void*, u32*);
int __poll_chk(void*, size, int, size), __ppoll_chk(void*, size, const void*, const void*, size);
char *__getcwd_chk(char*, size, size), *__fgets_chk(char*, int, void*, size), *index(const char*, int), *rindex(const char*, int);
char *dirname(const char*), *secure_getenv(const char*);
void warn(const char*, ...), warnx(const char*, ...), bzero(void*, size), bcopy(const void*, void*, size), explicit_bzero(void*, size);
int bcmp(const void*, const void*, size);
void *valloc(size), *pvalloc(size), *fopen(const char*, const char*);
ssize getrandom(void*, size, u32);
extern const unsigned char in6addr_any[16], in6addr_loopback[16];

static int wrong;
#define IS(x, wanted) do { const long got = (long)(x); if (got != (long)(wanted)) { ++wrong; printf("WRONG %s = %ld\n", #x, got); } } while (0)

int vtest_main(int count, char** arguments) {
  volatile double zero = 0, one = 1, tiny = 4.9e-324;
  volatile float single = 1;
  IS(__fpclassifyd(one), 4); IS(__fpclassify(zero), 16); IS(__fpclassifyd(tiny), 8); IS(__fpclassifyd(one / zero), 1);
  IS(__fpclassifyd(zero / zero), 2); IS(__fpclassifyf(single), 4); IS(isnormal(one), 1); IS(isnormal(tiny), 0); IS(__isnormalf(single), 1);
  IS(isfinite(one / zero), 0); IS(isfinitef(single), 1); IS(__signbit(-one), 1); IS(__signbitf(single), 0);
#ifndef __arm__  // (a long double is a double there)
  volatile long double quad = 1, none = 0;
  IS(__fpclassifyl(quad), 4); IS(__fpclassifyl(quad / none), 1); IS(__fpclassifyl(none), 16); IS(__isfinitel(quad), 1);
  IS(__isinfl(-quad / none), 1); IS(__isnanl(none / none), 1); IS(__isnormall(quad), 1); IS(__signbitl(-quad), 1);
#endif
  for (int i = 0; i < 16; i++) { IS(in6addr_any[i], 0); IS(in6addr_loopback[i], i == 15); }

  unsigned char any[16] = {2, 0, 0, 0, 127, 0, 0, 1}, address[16];
  u32 length = 16;
  char data[8] = "", where[256] = "";
  const int in = socket(2, 2, 0), out = socket(2, 2, 0);
  struct { int fd; short events, happened; } wait = {in, 1, 0};
  IS(bind(in, any, 16), 0); IS(getsockname(in, address, &length), 0);
  IS(__sendto_chk(out, "hello", 5, 6, 0, address, 16), 5); IS(__poll_chk(&wait, 1, 5000, 8), 1);
#ifndef __arm__
  const long seconds[2] = {5, 0};
  IS(__ppoll_chk(&wait, 1, seconds, 0, 8), 1);
#endif
  length = 16;
  IS(__recvfrom_chk(in, data, 8, 8, 0, any, &length), 5); IS(length, 16); IS(memcmp(data, "hello", 5), 0);

  IS(__getcwd_chk(where, 256, 256) == where && where[0] == '/', 1);
  void* const file = fopen("/proc/self/cmdline", "r");
  IS(file && __fgets_chk(where, 256, file, 256) == where, 1);
  char path[16] = "a/b/c.txt";
  IS(index(path, '/') - path, 1); IS(rindex(path, '/') - path, 3); IS(memcmp(dirname(path), "a/b", 4), 0); IS(bcmp(path, "a/b", 3), 0);
  bcopy(path, data, 4); IS(memcmp(data, "a/b/", 4), 0);
  bzero(path, 16); IS(path[0] + path[8], 0);
  explicit_bzero(data, 8); IS(data[1], 0);
  IS((size)valloc(100) % 4096, 0); IS((size)pvalloc(100) % 4096, 0);
  IS(secure_getenv("NO_SUCH_NAME"), 0); IS(getrandom(path, 16, 0), 16);
  warnx("a warning, %d of %s", 7, "ten");
  *__errno() = 2;
  warn("no %s", "file");
  printf("GAME CALLS: %d wrong\n", wrong);
  return wrong;
}
