/*
 * libq1jedi: Quest 2 Touch controllers on the Quest 1's tracking (issue #77, docs/controllers-native.md section 9).
 * A bionic library, preloaded into two of Meta's processes; it changes them in memory and nothing on disk.
 *  - sensors HAL: libsyncboss is taught the Jedi controller and can no longer update a controller's firmware
 *    (q1jedi.h, all or nothing), and the HAL is told of one controller a hand, the last one a button was pressed on
 *    (q1ctlpick.h), whatever its kind;
 *  - trackingservice: a Jedi controller gets the Quest 2's LED model (getControllerModel, imported from
 *    libtrackingutils, so this definition comes first).
 * Built by tools/build-native.sh and src/q1track/build.sh.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <link.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "q1ctlpick.h"
#include "q1jedi.h"
#include "q1touchplus.h"

#define EXPORT __attribute__((visibility("default")))
#define LOG(...) fprintf(stderr, "q1jedi: " __VA_ARGS__)

static uint64_t g_table[4];
static uint8_t g_entry[Q1JEDI_ENTRY_SIZE] __attribute__((aligned(16)));
static uint8_t g_entry_tp[Q1JEDI_ENTRY_SIZE] __attribute__((aligned(16)));
static int (*g_up_to_date)(void *dev);
static uint64_t g_callbacks[4];
static int (*g_keep)(uint8_t *state, uint32_t type, const uint8_t *data);
static void (*g_touches)(uint8_t *record, void *h, const uint8_t *state, void *dev);
static void (*g_process)(void *h, void *dev, const uint8_t *packet, const uint8_t *, const uint8_t *, uint32_t, const void *);
static void (*g_lcon)(void *h, void *dev, const uint8_t *packet, uint32_t len);

/* the touch chunk of each controller, whole: LCON's decoder keeps its first byte only. By the address of the decoder's state for it */
static struct { const uint8_t *state; uint32_t raw; int there; } g_touch[4];

static int keep(uint8_t *state, uint32_t type, const uint8_t *data)
{
	const uint32_t n = (data[-2] | data[-1] << 8) >> 5 & 0x7f; /* the chunk's header comes before it */
	if ((type & 31) == Q1JEDI_CHUNK_TOUCH)
		for (int i = 0; i < 4; i++)
			if (!g_touch[i].state || g_touch[i].state == state) {
				g_touch[i].state = state;
				g_touch[i].raw = data[0] | (n > 1 ? data[1] << 8 : 0);
				g_touch[i].there = n > 1;
				break;
			}
	return g_keep(state, type, data);
}

static void touches(uint8_t *record, void *h, const uint8_t *state, void *dev)
{
	g_touches(record, h, state, dev);
	uint32_t type;
	memcpy(&type, (const uint8_t *)dev + 16, sizeof(type));
	for (int i = 0; i < 4; i++)
		if (g_touch[i].state == state && g_touch[i].there)
			q1tp_decode_touches(record, type, g_touch[i].raw, g_touch[i].there);
}

static void notify(void *h, void *dev, const uint8_t *packet, uint32_t len)
{
	if (q1jedi_whole(len))
		g_process(h, dev, packet, packet + 0x13, packet + 0x17, len - 0x13, g_callbacks);
	else
		g_lcon(h, dev, packet, len);
}

static int up_to_date(void *dev)
{
	uint32_t type;
	memcpy(&type, (const uint8_t *)dev + 16, sizeof(type));
	return q1tp_skip_version_check(type) ? 1 : g_up_to_date(dev);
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
	memcpy(g_callbacks, base + Q1JEDI_CALLBACKS, sizeof(g_callbacks));
	g_callbacks[1] = (uint64_t)(uintptr_t)keep, g_callbacks[3] = (uint64_t)(uintptr_t)touches;
	g_keep = (int (*)(uint8_t *, uint32_t, const uint8_t *))(uintptr_t)(base + Q1JEDI_KEEP);
	g_touches = (void (*)(uint8_t *, void *, const uint8_t *, void *))(uintptr_t)(base + Q1JEDI_TOUCHES);
	g_process = (void (*)(void *, void *, const uint8_t *, const uint8_t *, const uint8_t *, uint32_t, const void *))(uintptr_t)(base + Q1JEDI_PROCESS);
	g_lcon = (void (*)(void *, void *, const uint8_t *, uint32_t))(uintptr_t)(base + Q1JEDI_LCON_NOTIFY);
	q1jedi_patch(base, tramp, (uint64_t)(uintptr_t)up_to_date, g_table, g_entry, "q1-no-firmware.bin", (uint64_t)(uintptr_t)notify);
	/* add the Touch Plus entry as a third in the table (issue #78): q1jedi_patch left g_table = {LCON, Jedi, NULL}; extend to
	 * {LCON, Jedi, Touch Plus, NULL}. The table slot already points to g_table, and nothing of libsyncboss runs yet. */
	q1tp_entry(g_entry_tp, base + Q1JEDI_LCON, "q1-no-firmware.bin", (uint64_t)(uintptr_t)notify);
	g_table[2] = (uint64_t)(uintptr_t)g_entry_tp;
	g_table[3] = 0;
	flush(tramp, 32);
	mprotect(tramp, 4096, PROT_READ | PROT_EXEC);
	flush(base + Q1JEDI_UP_TO_DATE, 16);
	flush(base + Q1JEDI_UPDATE, 8);
	protect(base, Q1JEDI_UP_TO_DATE, PROT_READ | PROT_EXEC);
	protect(base, Q1JEDI_UPDATE, PROT_READ | PROT_EXEC);
	protect(base, Q1JEDI_TABLE_SLOT, PROT_READ);
	LOG("Quest 2 and Touch Plus controllers known to libsyncboss; controller firmware updates refused\n");
}

/* --- one controller a hand (q1ctlpick.h): the three functions the HAL reads the controllers with, all it calls of that kind --- */
static struct q1pick g_pick;
static pthread_mutex_t g_pick_lock = PTHREAD_MUTEX_INITIALIZER;
/* Changes of the one in use, part of the list's generation from this bit on. Callers (libq1wmrhal, which is loaded before this library
 * and waits through it, and the HAL) take an answer with the generation they had for a wait whose time is up, and drop it: libsyncboss
 * answers so. 2026-12-23: without a part of ours three changes of four never reached Meta's service (worn: the controller let go of
 * disappeared, the new one came only sometimes). */
#define PICK_GEN_SHIFT 20
static uint32_t g_pick_gen;
/* the thread inside libsyncboss's wait for us, which makes its list through syncboss_input_enumerate below (it calls it by its exported
 * name): picked from once, by the wait. Picked from twice, a controller put aside read as off and its button did nothing (worn) */
static int g_waiting, g_wait_listed;
static pthread_t g_waiter;

static int64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static void *next(void **f, const char *name)
{
	if (!__atomic_load_n(f, __ATOMIC_ACQUIRE))
		__atomic_store_n(f, dlsym(RTLD_NEXT, name), __ATOMIC_RELEASE);
	return *f;
}

EXPORT int syncboss_input_enumerate(void *h, uint8_t *info, int *count, uint32_t *generation)
{
	static void *f;
	int (*real)(void *, uint8_t *, int *, uint32_t *) = (int (*)(void *, uint8_t *, int *, uint32_t *))next(&f, "syncboss_input_enumerate");
	const int r = real(h, info, count, generation);
	if (__atomic_load_n(&g_waiting, __ATOMIC_ACQUIRE) && pthread_equal(g_waiter, pthread_self())) {
		g_wait_listed = !r;
		return r;
	}
	if (!r) {
		pthread_mutex_lock(&g_pick_lock);
		q1pick_list(&g_pick, info, *count, now_us());
		if (generation)
			*generation += g_pick_gen << PICK_GEN_SHIFT;
		pthread_mutex_unlock(&g_pick_lock);
	}
	return r;
}

EXPORT int syncboss_input_wait_for_device_change_and_enumerate(void *h, uint32_t *generation, uint32_t timeout_ms, uint8_t *info, int *count)
{
	static void *f;
	int (*real)(void *, uint32_t *, uint32_t, uint8_t *, int *) = (int (*)(void *, uint32_t *, uint32_t, uint8_t *, int *))next(
	    &f, "syncboss_input_wait_for_device_change_and_enumerate");
	const int room = *count;
	const uint32_t had = *generation, theirs = had & ((1u << PICK_GEN_SHIFT) - 1);
	for (;;) {
		pthread_mutex_lock(&g_pick_lock);
		const int choice = q1pick_choice(&g_pick);
		const uint32_t ours = g_pick_gen << PICK_GEN_SHIFT;
		pthread_mutex_unlock(&g_pick_lock);
		*count = room;
		if (had - theirs != ours)
			return syncboss_input_enumerate(h, info, count, generation);
		/* with two controllers for one hand a press may change the list too: looked at 20 times a second then */
		const uint32_t step = choice && timeout_ms > 50 ? 50 : timeout_ms;
		uint32_t g = theirs;
		g_waiter = pthread_self(), g_wait_listed = 0;
		__atomic_store_n(&g_waiting, 1, __ATOMIC_RELEASE);
		const int r = real(h, &g, step, info, count);
		__atomic_store_n(&g_waiting, 0, __ATOMIC_RELEASE);
		timeout_ms -= step;
		/* its time up is -110 or 0 with the same generation */
		if ((r == -110 || (!r && g == theirs)) && timeout_ms)
			continue;
		if (!r && g_wait_listed) {
			pthread_mutex_lock(&g_pick_lock);
			q1pick_list(&g_pick, info, *count, now_us());
			pthread_mutex_unlock(&g_pick_lock);
		}
		*generation = g + ours; /* a press since then: the next wait returns at once */
		return r;
	}
}

EXPORT int syncboss_wait_on_stream_data_exclusive(void *h, uint32_t timeout_ms, uint8_t *record)
{
	static void *f;
	int (*real)(void *, uint32_t, uint8_t *) = (int (*)(void *, uint32_t, uint8_t *))next(&f, "syncboss_wait_on_stream_data_exclusive");
	for (;;) {
		const int r = real(h, timeout_ms, record);
		if (r)
			return r;
		int changed = 0;
		pthread_mutex_lock(&g_pick_lock);
		const int pass = q1pick_record(&g_pick, q1pick_u32(record + 8), record + 16, now_us(), &changed);
		g_pick_gen += (uint32_t)changed;
		pthread_mutex_unlock(&g_pick_lock);
		if (changed)
			LOG("a button of the hand's other controller: it is in use now\n");
		if (pass)
			return 0;
	}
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
