// quest1_android_hal.c: Meta's Vulkan driver opened in an Android that is not Meta's (Lepton, issue #94). Installed for an application under
// the driver's name, vulkan.adreno.so, and needs the driver itself beside it, vulkan.msm8998.so: Android's loader finds HMI in there.
//
// 2026-12-24: the driver died at its first call (vkEnumerateInstanceVersion), in Android's gpuservice as in the application. It asks Android
// for the graphics memory module ("gralloc"), opens it, and calls the function at 128 bytes into what it gets, without a look at its
// version: getFunction() of the second kind of module, the one Meta's own is. Lepton's module, drawing in software, is of the first kind, with
// free() there: free(device, 0x1000). Without any module the driver refuses to start.
//
// So the driver gets a module of the second kind from here, and only the driver: its hw_get_module is looked up in the library that was
// opened, this one, before libhardware.so. Android goes on with its own. The one function the driver takes from it (PERFORM,
// Qualcomm's) tells how a buffer of Android's was allocated. SteamVR's images are no such buffers. An application's Android window is made
// of them, from memory the GPU does not know here, and is refused.
#include <dlfcn.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __ANDROID__
#include <android/log.h>
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "quest1_hal", __VA_ARGS__)
#else
#include <stdio.h>
#define LOG(...) (fprintf(stderr, "[quest1_hal] " __VA_ARGS__), fputc('\n', stderr))
#endif

// Android's hardware/hardware.h and hardware/gralloc1.h (64-bit), what is used of them
struct module;
struct device
{
	uint32_t tag, version;
	const struct module *module;
	uint64_t reserved[12];
	int (*close)(struct device *);
	void (*getCapabilities)(struct device *, uint32_t *n, int32_t *caps);
	void *(*getFunction)(struct device *, int32_t what);
};
struct module
{
	uint32_t tag;
	uint16_t module_api_version, hal_api_version;
	const char *id, *name, *author;
	const struct methods
	{
		int (*open)(const struct module *, const char *id, struct device **out);
	} *methods;
	void *dso;
	uint64_t reserved[25];
};
_Static_assert(offsetof(struct device, getFunction) == 128 && offsetof(struct module, methods) == 32 && sizeof(struct module) == 248,
               "Android's layout");

#define TAG(a, b, c, d) ((uint32_t)(a) << 24 | (b) << 16 | (c) << 8 | (d))
#define PERFORM 0x1000

static int perform(struct device *d, int op, ...)
{
	static uint64_t said;
	uint64_t bit = 1ull << (op & 63);
	(void)d;
	if (!(__atomic_fetch_or(&said, bit, __ATOMIC_RELAXED) & bit))
		LOG("the driver asks about a buffer of Android's (operation %d): not known here", op);
	return -22; // EINVAL, as Meta's module says of a buffer that is not its own
}

static void *get_function(struct device *d, int32_t what)
{
	(void)d;
	return what == PERFORM ? (void *)perform : NULL;
}
static void get_capabilities(struct device *d, uint32_t *n, int32_t *caps) { (void)d, (void)caps; *n = 0; }
static int close_device(struct device *d) { (void)d; return 0; }

static int open_device(const struct module *m, const char *id, struct device **out)
{
	static struct device dev = {.tag = TAG('H', 'W', 'D', 'T'), .version = 0x01000000, .close = close_device,
	                            .getCapabilities = get_capabilities, .getFunction = get_function};
	(void)id;
	dev.module = m;
	*out = &dev;
	return 0;
}

__attribute__((visibility("default"))) int hw_get_module(const char *id, const struct module **out)
{
	static const struct methods methods = {open_device};
	static const struct module gralloc = {.tag = TAG('H', 'W', 'M', 'T'), .module_api_version = 0x0100, .id = "gralloc",
	                                      .name = "none, for Meta's Vulkan driver", .author = "Quest1-SteamOS", .methods = &methods};
	if (!strcmp(id, "gralloc")) {
		LOG("Meta's driver gets its graphics memory module from here");
		*out = &gralloc;
		return 0;
	}
	void *lib = dlopen("libhardware.so", RTLD_NOW);
	int (*real)(const char *, const struct module **) = lib ? (int (*)(const char *, const struct module **))dlsym(lib, "hw_get_module") : NULL;
	return real ? real(id, out) : -2;
}
