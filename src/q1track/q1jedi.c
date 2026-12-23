/*
 * libq1jedi: Quest 2 Touch controllers on the Quest 1's tracking (issue #77, docs/controllers-native.md section 9).
 * A bionic library, preloaded into two of Meta's processes; it changes them in memory and nothing on disk.
 *  - sensors HAL: libsyncboss is taught the Jedi controller and can no longer update a controller's firmware
 *    (q1jedi.h, all or nothing);
 *  - trackingservice: a Jedi controller gets the Quest 2's LED model (getControllerModel, imported from
 *    libtrackingutils, so this definition comes first).
 * Built by tools/build-native.sh and src/q1track/build.sh.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <link.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "q1jedi.h"

#define EXPORT __attribute__((visibility("default")))
#define LOG(...) fprintf(stderr, "q1jedi: " __VA_ARGS__)

static uint64_t g_table[3];
static uint8_t g_entry[Q1JEDI_ENTRY_SIZE] __attribute__((aligned(16)));
static int (*g_up_to_date)(void *dev);

static int up_to_date(void *dev)
{
	uint32_t type;
	memcpy(&type, (const uint8_t *)dev + 16, sizeof(type));
	return q1jedi_is_jedi(type) ? 1 : g_up_to_date(dev);
}

/* new instructions seen by the instruction fetch (no libgcc helper: bionic has none) */
static void flush(const void *from, size_t n)
{
#ifdef __aarch64__
	const uintptr_t line = 64, a = (uintptr_t)from & ~(line - 1), end = (uintptr_t)from + n;
	for (uintptr_t p = a; p < end; p += line)
		__asm__ volatile("dc cvau, %0" ::"r"(p) : "memory");
	__asm__ volatile("dsb ish" ::: "memory");
	for (uintptr_t p = a; p < end; p += line)
		__asm__ volatile("ic ivau, %0" ::"r"(p) : "memory");
	__asm__ volatile("dsb ish\n\tisb" ::: "memory");
#else
	(void)from, (void)n;
#endif
}

static int protect(uint8_t *base, uint32_t off, int prot)
{
	const uintptr_t page = 4096, a = ((uintptr_t)base + off) & ~(page - 1);
	return mprotect((void *)a, (uintptr_t)base + off + 16 - a, prot);
}

static int find(struct dl_phdr_info *info, size_t size, void *out)
{
	const char *name = info->dlpi_name ? strrchr(info->dlpi_name, '/') : 0;
	if (!name || strcmp(name, "/libsyncboss.so"))
		return 0;
	/* the writable segment must reach what is read and written: another build's would not be read past its end */
	for (int i = 0; i < info->dlpi_phnum; i++) {
		const ElfW(Phdr) *p = &info->dlpi_phdr[i];
		if (p->p_type == PT_LOAD && (p->p_flags & PF_W) && p->p_vaddr + p->p_memsz >= Q1JEDI_IMAGE_END)
			*(uint8_t **)out = (uint8_t *)(uintptr_t)info->dlpi_addr;
	}
	return 1;
}

/* before the HAL's main: one thread, nothing of libsyncboss running */
__attribute__((constructor)) static void start(void)
{
	uint8_t *base = 0;
	const char *why;
	dl_iterate_phdr(find, &base);
	if (!base)
		return; /* not the sensors HAL, or another build of the library */
	if (!q1jedi_check(base, &why)) {
		LOG("libsyncboss is not the build this knows (%s): Quest 2 controllers stay unknown\n", why);
		return;
	}
	uint32_t *tramp = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (tramp == MAP_FAILED)
		return;
	const int rwx = PROT_READ | PROT_WRITE | PROT_EXEC;
	if (protect(base, Q1JEDI_UP_TO_DATE, rwx) || protect(base, Q1JEDI_UPDATE, rwx) ||
	    protect(base, Q1JEDI_TABLE_SLOT, PROT_READ | PROT_WRITE)) {
		LOG("libsyncboss cannot be made writable: Quest 2 controllers stay unknown\n");
		return; /* nothing written */
	}
	g_up_to_date = (int (*)(void *))(uintptr_t)tramp;
	q1jedi_patch(base, tramp, (uint64_t)(uintptr_t)up_to_date, g_table, g_entry, "q1-no-firmware.bin");
	flush(tramp, 32);
	mprotect(tramp, 4096, PROT_READ | PROT_EXEC);
	flush(base + Q1JEDI_UP_TO_DATE, 16);
	flush(base + Q1JEDI_UPDATE, 8);
	protect(base, Q1JEDI_UP_TO_DATE, PROT_READ | PROT_EXEC);
	protect(base, Q1JEDI_UPDATE, PROT_READ | PROT_EXEC);
	protect(base, Q1JEDI_TABLE_SLOT, PROT_READ);
	LOG("Quest 2 controllers known to libsyncboss; controller firmware updates refused\n");
}

/* the HAL imports it: refused here too, whether or not the library could be patched */
EXPORT int syncboss_input_update_firmware(void)
{
	LOG("a controller firmware update was asked for: refused\n");
	return -1;
}

/* OVR::Tracking::getControllerModel(OVR::Sensors::ControllerType, OVR::Sensors::ControllerAddr) */
#define MODEL_SYM "_ZN3OVR8Tracking18getControllerModelENS_7Sensors14ControllerTypeENS1_14ControllerAddrE"
EXPORT int q1jedi_controller_model(int type, uint64_t addr) __asm__(MODEL_SYM);
EXPORT int q1jedi_controller_model(int type, uint64_t addr)
{
	static int (*real)(int, uint64_t);
	if (type == Q1JEDI_CONTROLLER_TYPE)
		return Q1JEDI_LED_MODEL;
	if (!real)
		real = (int (*)(int, uint64_t))dlsym(RTLD_NEXT, MODEL_SYM);
	return real ? real(type, addr) : 4000; /* 4000: the Quest 1's */
}
