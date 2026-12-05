/*
 * bionicprops: Android's system properties for bionic code in a user namespace (a Flatpak app's sandbox).
 *
 * Bionic maps /dev/__properties__ only when it is owned by root:root (prop_area.cpp, map_fd_ro). In a Flatpak
 * sandbox the user namespace maps the user only, so the file shows as owned by 65534 and bionic sees no property at
 * all. Android's Vulkan loader then waits forever for "hwservicemanager.ready" (libbase WaitForPropertyCreation:
 * vulkan::driver::EnumerateDeviceExtensionProperties asks configstore whether the display has HDR): Chromium's GPU
 * process spun at 100 % of a core on the Adreno's Vulkan (2026-12-05).
 *
 * In that case only, the __system_property_* functions the Android libraries import are given to them by libhybris'
 * hook callback (hybris_set_hook_callback, looked up before any of its own hooks), reading the same file the same
 * way bionic does (the "pre-split" single area tools/mkproparea.py writes), without the owner check. The callback is
 * registered as soon as libhybris is in the process: at start when the program links it, else when the code that
 * loads it calls quest1_bionicprops_register() (libhybris loads the Android libraries at their first use, later).
 * Outside a user namespace nothing changes: bionic reads the file itself.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define PROP_FILE "/dev/__properties__"
#define HYBRIS_COMMON "/opt/hybris/lib/libhybris-common.so.1"
#define PA_HDR 128          /* bytes_used, serial, magic, version, reserved[28] */
#define PA_MAGIC 0x504F5250
#define PA_VERSION 0xFC6ED0AB
#define PROP_VALUE_MAX 92
#define BT_PROP 4           /* prop_bt: namelen, prop, left, right, children, name[] */
#define BT_LEFT 8
#define BT_RIGHT 12
#define BT_CHILDREN 16
#define BT_NAME 20

static const uint8_t *area; /* the data after the header */
static size_t area_size;
static volatile const uint32_t *area_serial;

static uint32_t u32(uint32_t off) { return off + 4 <= area_size ? *(const volatile uint32_t *)(area + off) : 0; }

static bool map_area(void)
{
	int fd = open(PROP_FILE, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return false;
	struct stat st;
	void *p = MAP_FAILED;
	if (fstat(fd, &st) == 0 && st.st_size > PA_HDR)
		p = mmap(NULL, st.st_size, PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	if (p == MAP_FAILED)
		return false;
	const uint32_t *h = p;
	if (h[2] != PA_MAGIC || h[3] != PA_VERSION) {
		munmap(p, st.st_size);
		return false;
	}
	area_serial = &h[1];
	area = (const uint8_t *)p + PA_HDR;
	area_size = st.st_size - PA_HDR;
	return true;
}

/* children of a node form a binary search tree ordered by (length, bytes), as in bionic */
static uint32_t find_child(uint32_t node, const char *seg, uint32_t len)
{
	uint32_t cur = u32(node + BT_CHILDREN);
	while (cur && cur + BT_NAME < area_size) {
		uint32_t n = u32(cur);
		if (cur + BT_NAME + n > area_size)
			return 0;
		int c = len < n ? -1 : len > n ? 1 : memcmp(seg, area + cur + BT_NAME, len);
		if (!c)
			return cur;
		cur = u32(cur + (c < 0 ? BT_LEFT : BT_RIGHT));
	}
	return 0;
}

static const void *prop_find(const char *name)
{
	uint32_t node = 0;
	for (const char *s = name;;) {
		const char *dot = strchr(s, '.');
		uint32_t len = dot ? (uint32_t)(dot - s) : (uint32_t)strlen(s);
		if (!len || !(node = find_child(node, s, len)))
			return NULL;
		if (!dot)
			break;
		s = dot + 1;
	}
	uint32_t pi = u32(node + BT_PROP);
	return pi && pi + 4 + PROP_VALUE_MAX < area_size ? area + pi : NULL;
}

/* prop_info: serial (value length in its top byte), value[PROP_VALUE_MAX], name[] */
static uint32_t pi_serial(const void *pi) { return *(const volatile uint32_t *)pi; }
static const char *pi_value(const void *pi) { return (const char *)pi + 4; }
static const char *pi_name(const void *pi) { return (const char *)pi + 4 + PROP_VALUE_MAX; }

static int prop_read(const void *pi, char *name, char *value)
{
	uint32_t len = pi_serial(pi) >> 24;
	if (len >= PROP_VALUE_MAX)
		len = PROP_VALUE_MAX - 1;
	if (value) {
		memcpy(value, pi_value(pi), len);
		value[len] = 0;
	}
	if (name) {
		strncpy(name, pi_name(pi), 32); /* PROP_NAME_MAX, as bionic's deprecated read */
		name[31] = 0;
	}
	return (int)len;
}

static void prop_read_callback(const void *pi, void (*cb)(void *, const char *, const char *, uint32_t), void *cookie)
{
	char value[PROP_VALUE_MAX];
	prop_read(pi, NULL, value);
	cb(cookie, pi_name(pi), value, pi_serial(pi));
}

static int prop_get(const char *name, char *value)
{
	const void *pi = prop_find(name);
	if (!pi) {
		value[0] = 0;
		return 0;
	}
	return prop_read(pi, NULL, value);
}

static uint32_t prop_serial(const void *pi) { return pi_serial(pi); }
static uint32_t prop_area_serial(void) { return *area_serial; }

/* the area never changes in place here (device/holo-android-blobs.sh replaces the file): a wait for a change is
 * a sleep, up to its timeout */
static bool prop_wait(const void *pi, uint32_t old, uint32_t *new_serial, const struct timespec *timeout)
{
	for (;;) {
		uint32_t s = pi ? pi_serial(pi) : *area_serial;
		if (s != old) {
			if (new_serial)
				*new_serial = s;
			return true;
		}
		if (timeout) {
			nanosleep(timeout, NULL);
			return false;
		}
		sleep(1);
	}
}

static uint32_t prop_wait_any(uint32_t old)
{
	uint32_t s = old;
	prop_wait(NULL, old, &s, NULL);
	return s;
}

static void walk(uint32_t node, void (*fn)(const void *, void *), void *cookie, int depth)
{
	if (!node || node >= area_size || depth > 64)
		return;
	uint32_t pi = u32(node + BT_PROP);
	if (pi && pi + 4 + PROP_VALUE_MAX < area_size)
		fn(area + pi, cookie);
	walk(u32(node + BT_LEFT), fn, cookie, depth + 1);
	walk(u32(node + BT_RIGHT), fn, cookie, depth + 1);
	walk(u32(node + BT_CHILDREN), fn, cookie, depth + 1);
}

static int prop_foreach(void (*fn)(const void *, void *), void *cookie)
{
	uint32_t root = u32(BT_CHILDREN);
	walk(root, fn, cookie, 0);
	return 0;
}

static void *hook(const char *sym, const char *requester)
{
	(void)requester;
	if (strncmp(sym, "__system_property_", 18) != 0)
		return NULL;
	sym += 18;
	static const struct { const char *name; void *fn; } table[] = {
		{"find", (void *)prop_find},         {"read", (void *)prop_read},
		{"read_callback", (void *)prop_read_callback}, {"get", (void *)prop_get},
		{"serial", (void *)prop_serial},     {"area_serial", (void *)prop_area_serial},
		{"wait", (void *)prop_wait},         {"wait_any", (void *)prop_wait_any},
		{"foreach", (void *)prop_foreach},
	};
	for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++)
		if (!strcmp(sym, table[i].name))
			return table[i].fn;
	return NULL;
}

static int state; /* 0: not decided yet, 1: hook registered, -1: nothing to do */

static void do_register(int mode)
{
	if (state)
		return;
	void *h = dlopen(HYBRIS_COMMON, mode);
	void (*set)(void *(*)(const char *, const char *)) =
		h ? (void (*)(void *(*)(const char *, const char *)))dlsym(h, "hybris_set_hook_callback") : NULL;
	if (!set)
		return; /* libhybris not loaded yet */
	set(hook);
	state = 1;
}

/* Called by whoever is about to load libhybris (src/vklayer-steamvr/quest1_vkshim.c, before its dlopen): it loads
 * libhybris' common library first, the one the wrappers then use. Not an interposed dlopen, which would make every
 * dlopen of the process search the library paths of this file instead of its caller's. */
__attribute__((visibility("default"))) void quest1_bionicprops_register(void)
{
	do_register(RTLD_NOW | RTLD_LOCAL);
}

__attribute__((constructor)) static void props_init(void)
{
	struct stat st;
	/* bionic reads the file itself when it can: owned by root:root, as it sees it */
	if (stat(PROP_FILE, &st) != 0 || (st.st_uid == 0 && st.st_gid == 0) || !map_area()) {
		state = -1;
		return;
	}
	do_register(RTLD_NOW | RTLD_NOLOAD); /* a program linked with libhybris */
}
