/* a32run.c: 32-bit code inside a 64-bit process (kernel/a32_run.c), as the init of a small machine in QEMU, or on the headset as a program.
 * What comes back from a system call, a fault, an unknown instruction, a signal and a halt; registers, thumb, the thread pointers and the
 * vector registers kept while threads take turns on the CPUs. SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/reboot.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define PR_A32_RUN 0x51314133
enum { SVC = 1, SIGNAL, FAULT, UNDEFINED };
struct state { uint32_t r[16], cpsr, tpidrurw, tpidruro, esr; uint64_t far; uint32_t halt, pad; };

static int bad;
#define CHECK(c, ...) do { if (!(c)) { bad++; printf("BAD line %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)

static long run(struct state *s) { return prctl(PR_A32_RUN, s, 0, 0, 0) < 0 ? -errno : 0; }
/* prctl's own return value is an int here: the raw call, with D0-D31 loaded and kept */
static long run_v(struct state *s, uint64_t *d)
{
	register long x0 asm("x0") = PR_A32_RUN, x1 asm("x1") = (long)s, x2 asm("x2") = 0, x3 asm("x3") = 0, x4 asm("x4") = 0, x8 asm("x8") = SYS_prctl;
	register uint64_t *x9 asm("x9") = d;
	asm volatile("ld1 {v0.2d-v3.2d},[x9],#64\nld1 {v4.2d-v7.2d},[x9],#64\nsub x9,x9,#128\n"
		     "svc #0\n"
		     "st1 {v0.2d-v3.2d},[x9],#64\nst1 {v4.2d-v7.2d},[x9],#64\nsub x9,x9,#128\n"
		     : "+r"(x0), "+r"(x9) : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x8)
		     : "memory", "cc", "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v8", "v9", "v10", "v11", "v12", "v13", "v14", "v15",
		       "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23", "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31");
	return x0;
}
static uint32_t *code;
static uint32_t put(int at, const uint32_t *w, int n)
{
	memcpy(code + at, w, n * 4);
	__builtin___clear_cache((char *)(code + at), (char *)(code + at + n));
	return (uint32_t)(uintptr_t)(code + at);
}
#define PUT(at, ...) put(at, (uint32_t[]){__VA_ARGS__}, sizeof((uint32_t[]){__VA_ARGS__}) / 4)

static sigjmp_buf back;
static void broken(int s) { siglongjmp(back, s); }
static volatile int hits;
static void on(int s) { (void)s; hits++; }

/* r0 += 1 for ever, d0 += 1 each time; the thread pointer looked at each time: a wrong one ends it by an unknown instruction */
static uint32_t loop_at, tls_loop;
static volatile int done;
static void *worker(void *p)
{
	uint32_t me = 0x1000 + (uint32_t)(uintptr_t)p;
	uint64_t d[16] = {[2] = me};
	struct state s = {.cpsr = 0x10, .tpidruro = me, .tpidrurw = ~me};
	s.r[1] = me, s.r[2] = ~me, s.r[3] = 20000, s.r[15] = tls_loop;
	uintptr_t mine;
	asm("mrs %0, tpidr_el0" : "=r"(mine));
	for (int i = 0; i < 300; i++) {
		s.r[0] = 0, s.r[15] = tls_loop;
		long why = run_v(&s, d);
		uintptr_t now;
		asm("mrs %0, tpidr_el0" : "=r"(now));
		CHECK(why == SVC && s.r[0] == 20000 && now == mine && d[2] == me, "thread %x: why %ld, r0 %u, pointer %d, d %lx", me, why, s.r[0], now == mine, (long)d[2]);
		if (why != SVC) break;
	}
	return 0;
}
static struct state spin = {.cpsr = 0x10};
static void *spinner(void *p)
{
	(void)p;
	spin.r[15] = loop_at;
	long why = run_v(&spin, (uint64_t[16]){0});
	CHECK(why == SIGNAL && spin.r[0] > 1000, "a signal: %ld, r0 %u", why, spin.r[0]);
	done = 1;
	return 0;
}

int main(void)
{
	setvbuf(stdout, 0, _IONBF, 0);
	uint64_t d[16] = {0};
	code = mmap((void *)0x200000, 65536, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
	CHECK(code != MAP_FAILED, "no memory below 4 GB");
	struct state s = {.cpsr = 0x10};

	/* a system call: registers come and go. add r0,r0,r1; add sp,sp,#8; mov lr,#5; svc 0x5154 */
	s.r[0] = 40, s.r[1] = 2, s.r[13] = 0x1000, s.r[7] = 77, s.r[15] = PUT(0, 0xe0800001, 0xe28dd008, 0xe3a0e005, 0xef005154);
	long why = run_v(&s, d);
	CHECK(why == SVC && s.r[0] == 42 && s.r[13] == 0x1008 && s.r[14] == 5 && s.r[7] == 77 && s.r[15] == 0x200010, "system call: %ld (%s) r0 %u pc %x", why, why < 0 ? strerror(-why) : "", s.r[0], s.r[15]);
	if (why == -EINVAL) puts("this kernel has no a32_run"), bad++;
	/* thumb: adds r0,#1 ; svc 9 ; and its bit is kept */
	s.r[15] = PUT(16, 0xdf093001), s.cpsr = 0x30;
	why = run_v(&s, d);
	CHECK(why == SVC && s.r[0] == 43 && s.r[15] == 0x200044 && (s.cpsr & 0x20), "thumb: %ld r0 %u pc %x cpsr %x", why, s.r[0], s.r[15], s.cpsr);
	/* a read of nothing: ldr r2,[r3] */
	s.cpsr = 0x10, s.r[3] = 0x12345678, s.r[15] = PUT(32, 0xe5932000);
	why = run_v(&s, d);
	CHECK(why == FAULT && s.far == 0x12345678 && s.r[15] == 0x200080 && !(s.esr & 64), "read fault: %ld far %lx esr %x", why, (long)s.far, s.esr);
	s.r[15] = PUT(32, 0xe5832000); /* str */
	why = run_v(&s, d);
	CHECK(why == FAULT && s.far == 0x12345678 && (s.esr & 64), "write fault: %ld far %lx esr %x", why, (long)s.far, s.esr);
	s.r[15] = 0x7000; /* no code */
	why = run_v(&s, d);
	CHECK(why == FAULT && s.far == 0x7000 && s.esr >> 26 == 0x20, "no code there: %ld far %lx esr %x", why, (long)s.far, s.esr);
	s.r[15] = PUT(32, 0xe7f000f0);
	why = run_v(&s, d);
	CHECK(why == UNDEFINED && s.r[15] == 0x200080, "udf: %ld", why);
	s.r[15] = PUT(32, 0xe1200070); /* bkpt */
	why = run_v(&s, d);
	CHECK(why == UNDEFINED && s.r[15] == 0x200080, "bkpt: %ld", why);
	/* vadd.i64 d0,d0,d1; vmov r0,r1,d0; svc */
	d[0] = 0x1122334455667788, d[1] = 1, d[2] = 1; /* (D1 is V1's low half) */
	s.r[15] = PUT(32, 0xf2300801, 0xec510b10, 0xef000000);
	why = run_v(&s, d);
	CHECK(why == SVC && s.r[0] == 0x55667789 && s.r[1] == 0x11223344 && d[0] == 0x1122334455667789, "D0 + D1: %ld %x %x", why, s.r[0], s.r[1]);
	/* halt, before it begins */
	s.halt = 1, s.r[15] = PUT(32, 0xef000000);
	why = run_v(&s, d);
	CHECK(why == SIGNAL && s.r[15] == 0x200080, "halt: %ld", why);
	s.halt = 0;
	CHECK(run((void *)8) == -EFAULT, "a wrong address");

	/* the state cannot be written when it comes back: the process gets its signal, by a call as by a bkpt (interrupts were off there) */
	struct sigaction segv = {.sa_handler = broken}, dfl = {.sa_handler = SIG_DFL};
	sigaction(SIGSEGV, &segv, 0);
	for (int i = 0; i < 2; i++) {
		struct state *ro = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		*ro = (struct state){.cpsr = 0x10};
		ro->r[15] = PUT(48 + i, i ? 0xe1200070 : 0xef000000);
		mprotect(ro, 4096, PROT_READ);
		const int sig = sigsetjmp(back, 1);
		if (!sig) run_v(ro, d);
		CHECK(sig == SIGSEGV, "a state that cannot be written, %s: signal %d", i ? "bkpt" : "a call", sig);
		munmap(ro, 4096);
	}
	sigaction(SIGSEGV, &dfl, 0);

	/* a signal of the process' own, to a thread that never comes back by itself */
	struct sigaction sa = {.sa_handler = on};
	sigaction(SIGUSR1, &sa, 0);
	loop_at = PUT(64, 0xe2800001, 0xeafffffd);
	pthread_t t[12];
	pthread_create(t, 0, spinner, 0);
	usleep(300000);
	pthread_kill(t[0], SIGUSR1);
	pthread_join(t[0], 0);
	CHECK(done && hits == 1, "the handler: %d", hits);

	/* 12 threads on 4 CPUs. mrc p15,0,r4,c13,c0,3 (URO); cmp r4,r1; udfne; mrc ..,2 (URW); cmp r4,r2; udfne; add r0,#1; cmp r0,r3; bne; svc */
	tls_loop = PUT(128, 0xee1d4f70, 0xe1540001, 0x1a000006, 0xee1d4f50, 0xe1540002, 0x1a000003, 0xe2800001, 0xe1500003, 0x1afffff6, 0xef000000, 0xe7f000f0);
	for (long i = 0; i < 12; i++) pthread_create(t + i, 0, worker, (void *)i);
	for (int i = 0; i < 12; i++) pthread_join(t[i], 0);

	/* its cost: a call and its way back */
	struct timespec a, b;
	s.r[15] = PUT(32, 0xef000000, 0xeafffffd);
	clock_gettime(CLOCK_MONOTONIC, &a);
	for (int i = 0; i < 200000; i++) run_v(&s, d);
	clock_gettime(CLOCK_MONOTONIC, &b);
	printf("%.0f ns a call\n", ((b.tv_sec - a.tv_sec) * 1e9 + b.tv_nsec - a.tv_nsec) / 200000);
	puts(bad ? "A32 WRONG" : "A32 RUNS AS IT SHOULD");
	if (getpid() == 1) sync(), reboot(RB_POWER_OFF);
	return bad != 0;
}
