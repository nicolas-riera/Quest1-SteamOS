// What the test kernel of issue #69 (Q1_FEX=1) gives a program: reads of the CPU's ID registers, and MAP_FIXED_NOREPLACE.
// A program that is /init, for QEMU (the headset's kernel for it: "Q1_FEX=1 tools/build-boot.sh vm WORK KO"):
//   mkdir r && aarch64-linux-gnu-gcc -static -O1 -o r/init tools/vm/fexcheck.c && (cd r && echo init | cpio -o -H newc | gzip > ../i.gz)
//   qemu-system-aarch64 -M virt -cpu cortex-a72 -m 512 -nographic -net none -no-reboot -kernel KO/Image.vm -initrd i.gz \
//     -append "console=ttyAMA0 rdinit=/init"
// Being static glibc, it reads MIDR_EL1 before its own main() as soon as the kernel says HWCAP_CPUID: a kernel that says so and
// does not give it has no program at all ("Attempted to kill init! exitcode=0x00000004", 2026-12-26).
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <unistd.h>
#define MFN 0x100000
static sigjmp_buf jb;
static void ill(int s) { siglongjmp(jb, s); }
#define RD(name, reg) do { unsigned long v = 0xdead; int s = sigsetjmp(jb, 1); if (!s) { __asm__ volatile("mrs %0, " reg : "=r"(v)); printf("%-18s %016lx\n", name, v); } else printf("%-18s signal %d\n", name, s); } while (0)
int main(void)
{
	mkdir("/proc", 0755); mount("proc", "/proc", "proc", 0, 0); mkdir("/dev", 0755); mount("devtmpfs", "/dev", "devtmpfs", 0, 0);
	int c = open("/dev/console", O_RDWR); if (c >= 0) { dup2(c, 0); dup2(c, 1); dup2(c, 2); }
	setvbuf(stdout, NULL, _IONBF, 0);
	signal(SIGILL, ill); signal(SIGSEGV, ill);
	printf("\nFEXT begin\nhwcap %lx cpuid %d atomics %d\n", getauxval(AT_HWCAP), !!(getauxval(AT_HWCAP) & (1 << 11)), !!(getauxval(AT_HWCAP) & (1 << 8)));
	RD("MIDR", "S3_0_C0_C0_0"); RD("MPIDR", "S3_0_C0_C0_5"); RD("REVIDR", "S3_0_C0_C0_6"); RD("ISAR0", "S3_0_C0_C6_0"); RD("ISAR1", "S3_0_C0_C6_1"); RD("PFR0", "S3_0_C0_C4_0");
	RD("MMFR0", "S3_0_C0_C7_0"); RD("MMFR2", "S3_0_C0_C7_2"); RD("ZFR0 (reserved)", "S3_0_C0_C4_4"); RD("SCTLR (must fail)", "S3_0_C1_C0_0"); RD("CTR_EL0", "S3_3_C0_C0_1"); RD("CNTVCT", "S3_3_C14_C0_2");
	{ int s = sigsetjmp(jb, 1); if (!s) { __asm__ volatile("mrs xzr, S3_0_C0_C0_0"); printf("read into xzr      ok\n"); } else printf("read into xzr      signal %d\n", s); }
	{ int s = sigsetjmp(jb, 1); if (!s) { __asm__ volatile("msr S3_0_C0_C0_0, xzr"); printf("write MIDR         went through\n"); } else printf("write MIDR         signal %d\n", s); }
	char *a = mmap(NULL, 16 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	strcpy(a + 8 * 4096, "kept");
	void *r = mmap(a + 4 * 4096, 8 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MFN, -1, 0);
	printf("noreplace, taken:            %s %s, what was there: %s\n", r == MAP_FAILED ? "refused" : "GIVEN", r == MAP_FAILED ? strerror(errno) : "", a + 8 * 4096);
	munmap(a, 16 * 4096);
	r = mmap(a, 4 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MFN, -1, 0);
	printf("noreplace, free:             %s\n", r == a ? "there" : r == MAP_FAILED ? strerror(errno) : "ELSEWHERE");
	r = mmap(a + 3 * 4096, 4 * 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MFN, -1, 0);
	printf("noreplace, end of another:   %s\n", r == MAP_FAILED ? strerror(errno) : "GIVEN");
	r = mmap(a - 2 * 4096, 3 * 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MFN, -1, 0);
	printf("noreplace, begins before it: %s\n", r == MAP_FAILED ? strerror(errno) : "GIVEN");
	r = mmap(a, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
	printf("MAP_FIXED as before:         %s\n", r == a ? "there" : "NOT");
	r = mmap((void *)(1ul << 47), 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MFN, -1, 0);
	printf("noreplace, past 39 bits:     %s\n", r == MAP_FAILED ? strerror(errno) : "GIVEN");
	printf("noreplace, not a page's:     "); r = mmap(a + 0x10000 + 7, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MFN, -1, 0); printf("%s\n", r == MAP_FAILED ? strerror(errno) : "GIVEN");
	FILE *f = fopen("/proc/cpuinfo", "r"); char l[512]; while (f && fgets(l, sizeof l, f)) if (!strncmp(l, "Features", 8)) { fputs(l, stdout); break; }
	printf("FEXT end\n"); sync(); reboot(RB_POWER_OFF); return 0;
}
