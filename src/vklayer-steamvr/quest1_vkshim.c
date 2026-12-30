// quest1_vkshim: a minimal libvulkan.so.1 for SteamVR on the Quest 1 (Holo + libhybris).
//
// The libvulkan.so.1 in /opt/hybris/lib wraps Android's loader, which never reads implicit-layer
// manifests, and it is not a Khronos ICD (no vk_icd* entry points; the Khronos loader would also
// overwrite the first word of every dispatchable handle, which the Android loader owns). So for
// SteamVR only, this library takes the place of libvulkan.so.1 (directory first on
// LD_LIBRARY_PATH) and chains: application -> quest1 compat layer -> hybris libvulkan.
// vrcompositor and vrserver dlopen libvulkan.so.1 and resolve everything through
// vkGetInstanceProcAddr / vkGetDeviceProcAddr; for programs linked with it, quest1_exports.c has every function as a symbol.
//
// It also lets X11 clients present (quest1_wsi_x11.c, QUEST1_VKSHIM_WSI=1): the Android loader only
// knows Android/Wayland surfaces, the Steam webhelper's ANGLE Vulkan backend needs VK_KHR_xcb_surface.
//
// Env: QUEST1_VKSHIM_NEXT  (default /opt/hybris/lib/libvulkan.so.1)
//      QUEST1_VKSHIM_LAYER (default /usr/local/lib/libVkLayer_quest1_steamvr_compat.so, "none": no layer)
//      QUEST1_VKSHIM_WSI=1 X11 surfaces and swapchains
//      QUEST1_VKSHIM_CACHED_READBACK=1 really cached memory for CPU readback (see "readback memory" below)
//      QUEST1_VKSHIM_NO_MUTABLE=1 render targets without MUTABLE_FORMAT so that the blob compresses them (see below)
//      QUEST1_VKSHIM_MEM_CACHE=1 freed device memory of 1 MB and more kept for the next allocation (see below)
//      QUEST1_VKSHIM_EMULATE=1 device extensions today's ANGLE requires and the blob lacks (see below)
//      QUEST1_VKSHIM_PLACED=1 placed Vulkan maps for Wine; 0 keeps them off. Unset, they are on only
//      for a process with WINEPREFIX (Proton). SteamVR, Steam's ANGLE and Encore do not get them.
//      QUEST1_VKSHIM_BC=1 PC block-compressed textures, rewritten as ETC2 (quest1_vkshim_bc.c)
#define _GNU_SOURCE // program_invocation_short_name
#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include "quest1_readback.h"
#include "quest1_steamrt.h"
#include "quest1_vkshim_bc.h"
#include "quest1_wsi.h"

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "quest1_names.h"
#include "quest1_onequeue.h"

#define EXPORT __attribute__((visibility("default")))

static PFN_vkGetInstanceProcAddr next_gipa;
static PFN_vkGetDeviceProcAddr next_gdpa;
static PFN_vkGetInstanceProcAddr layer_gipa;
static PFN_vkGetDeviceProcAddr layer_gdpa;
// the next element of the chain: the layer, or hybris directly
static PFN_vkGetInstanceProcAddr down_gipa;
static PFN_vkGetDeviceProcAddr down_gdpa;
static pthread_once_t once = PTHREAD_ONCE_INIT;

// The FEX TLS fix is an LD_AUDIT library. fex-compat-tool deletes LD_PRELOAD and
// keeps LD_AUDIT, and loading that fix from this shim was too late (2026-12-28:
// guest vulkaninfo switched the thread pointer and then exited 139).

static void load(void)
{
	const char *np = getenv("QUEST1_VKSHIM_NEXT");
	const char *lp = getenv("QUEST1_VKSHIM_LAYER");
	if (!np)
		np = "/opt/hybris/lib/libvulkan.so.1";
	char lp_buf[256];
	if (!lp)
		lp = "/usr/local/lib/libVkLayer_quest1_steamvr_compat.so";
	lp = q1_steamrt_path(lp, lp_buf, sizeof(lp_buf));
	// by absolute path, so it does not resolve to ourselves through the shared soname; DEEPBIND
	// because the hybris wrapper looks its own vk* symbols up, which would otherwise find ours
	// Android's properties in a Flatpak sandbox (src/bionictls/bionicprops.c), before hybris loads any Android
	// library. Steam's FEX helper deletes LD_PRELOAD, so the shim opens libbionictls itself
	// (2026-12-28). Linking that library into the LD_AUDIT fix loaded it in the audit
	// namespace and guest vulkaninfo died in ld.so.
	if (!dlsym(RTLD_DEFAULT, "quest1_bionicprops_register"))
		dlopen("/opt/hybris/lib/libbionictls.so", RTLD_NOW | RTLD_GLOBAL);
	void (*props)(void) = (void (*)(void))dlsym(RTLD_DEFAULT, "quest1_bionicprops_register");
	if (props)
		props();
	void *next = dlopen(np, RTLD_NOW | RTLD_LOCAL | RTLD_DEEPBIND);
	if (!next) {
		fprintf(stderr, "quest1_vkshim: %s\n", dlerror());
		return;
	}
	next_gipa = (PFN_vkGetInstanceProcAddr)dlsym(next, "vkGetInstanceProcAddr");
	next_gdpa = (PFN_vkGetDeviceProcAddr)dlsym(next, "vkGetDeviceProcAddr");

	int nolayer = !*lp || strcmp(lp, "none") == 0;
	void *layer = nolayer ? NULL : dlopen(lp, RTLD_NOW | RTLD_LOCAL);
	PFN_vkNegotiateLoaderLayerInterfaceVersion neg =
	    layer ? (PFN_vkNegotiateLoaderLayerInterfaceVersion)dlsym(layer, "vkNegotiateLoaderLayerInterfaceVersion") : NULL;
	VkNegotiateLayerInterface ni = {LAYER_NEGOTIATE_INTERFACE_STRUCT, NULL, 2};
	if (neg && neg(&ni) == VK_SUCCESS) {
		layer_gipa = ni.pfnGetInstanceProcAddr;
		layer_gdpa = ni.pfnGetDeviceProcAddr;
	} else if (!nolayer) {
		fprintf(stderr, "quest1_vkshim: no compat layer (%s), passing straight through\n",
		        layer ? "no vkNegotiateLoaderLayerInterfaceVersion" : dlerror());
	}
	down_gipa = layer_gipa ? layer_gipa : next_gipa;
	down_gdpa = layer_gdpa ? layer_gdpa : next_gdpa;
	wsi_set_down(down_gipa);
	fprintf(stderr, "quest1_vkshim[%d]: next %s, layer %s, X11 WSI %s\n", (int)getpid(), np,
	        layer_gipa ? lp : "none", wsi_enabled() ? "on" : "off");
}

#define READY() pthread_once(&once, load)

// vkCreateDevice and the physical device wrappers need an instance to look the next entry point up: the one the
// physical device is of. Android's loader (and Khronos') gives both the same first word. Until 2026-12-28 it was the
// last one made or asked about, destroyed or not: Beat Saber on Proton makes and destroys several, and the loader
// read a freed one in vkCreateDevice (access violation at 0x1b).
#define LIVE_MAX 64
static struct
{
	void *key;
	VkInstance in;
} live[LIVE_MAX]; //!< oldest first
static unsigned live_count;
static pthread_mutex_t live_lock = PTHREAD_MUTEX_INITIALIZER;

static void instance_gone(VkInstance in)
{
	pthread_mutex_lock(&live_lock);
	unsigned n = 0;
	for (unsigned i = 0; i < live_count; i++)
		if (live[i].in != in)
			live[n++] = live[i];
	live_count = n;
	pthread_mutex_unlock(&live_lock);
}

static void instance_made(VkInstance in)
{
	instance_gone(in);
	pthread_mutex_lock(&live_lock);
	if (live_count == LIVE_MAX)
		memmove(&live[0], &live[1], --live_count * sizeof(live[0]));
	live[live_count].key = *(void **)in;
	live[live_count++].in = in;
	pthread_mutex_unlock(&live_lock);
}

//! The living instance of this physical device; without a match, the newest living one.
static VkInstance instance_of(VkPhysicalDevice pd)
{
	void *key = *(void **)pd;
	pthread_mutex_lock(&live_lock);
	VkInstance in = live_count ? live[live_count - 1].in : VK_NULL_HANDLE;
	for (unsigned i = live_count; i--;)
		if (live[i].key == key) {
			in = live[i].in;
			break;
		}
	pthread_mutex_unlock(&live_lock);
	return in;
}

// the library's functions as symbols (quest1_exports.c, at the end)
struct x_table;
static struct x_table *x_instances, *x_devices;
static void x_created(struct x_table **list, void *handle);

// the layer may register dispatchable objects it creates itself; the Android loader below already
// owns their dispatch word, so there is nothing to set
static VKAPI_ATTR VkResult VKAPI_CALL set_instance_data(VkInstance i, void *o) { return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL set_device_data(VkDevice d, void *o) { return VK_SUCCESS; }

static int is_wsi_ext(const char *name)
{
	for (unsigned k = 0; k < wsi_instance_ext_count; k++)
		if (strcmp(name, wsi_instance_exts[k]) == 0)
			return 1;
	return 0;
}

EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *alloc,
                                                       VkInstance *out)
{
	READY();
	if (!next_gipa)
		return VK_ERROR_INITIALIZATION_FAILED;
	// the X11 surface extensions are implemented here: do not pass them down; the others once (quest1_names.h)
	VkInstanceCreateInfo filtered = *ci;
	const char *names[128];
	if (ci->enabledExtensionCount <= 128) {
		uint32_t n = 0;
		for (uint32_t i = 0; i < ci->enabledExtensionCount; i++) {
			const char *name = ci->ppEnabledExtensionNames[i];
			// 2026-12-27: the Adreno driver lists VK_EXT_debug_utils and then fails
			// vkCreateInstance with VK_ERROR_EXTENSION_NOT_PRESENT. The SteamVR layer
			// already drops it; a client with QUEST1_VKSHIM_LAYER=none reaches the driver
			// through this shim, and Terraria's instance failed until the name was dropped.
			if (strcmp(name, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0)
				continue;
			if (!wsi_enabled() || !is_wsi_ext(name))
				q1_name_add(names, &n, name);
		}
		filtered.enabledExtensionCount = n;
		filtered.ppEnabledExtensionNames = names;
		ci = &filtered;
	}
	PFN_vkCreateInstance create = (PFN_vkCreateInstance)next_gipa(VK_NULL_HANDLE, "vkCreateInstance");
	VkInstanceCreateInfo copy = *ci;
	if (layer_gipa) {
		VkLayerInstanceLink link = {NULL, next_gipa, NULL};
		VkLayerInstanceCreateInfo data = {VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO, ci->pNext,
		                                  VK_LOADER_DATA_CALLBACK};
		data.u.pfnSetInstanceLoaderData = set_instance_data;
		VkLayerInstanceCreateInfo chain = {VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO, &data, VK_LAYER_LINK_INFO};
		chain.u.pLayerInfo = &link;
		copy.pNext = &chain;
		create = (PFN_vkCreateInstance)layer_gipa(VK_NULL_HANDLE, "vkCreateInstance");
		VkResult r = create(&copy, alloc, out);
		if (r == VK_SUCCESS) {
			instance_made(*out);
			x_created(&x_instances, *out);
			wsi_instance_created(*out);
		}
		return r;
	}
	VkResult r = create(&copy, alloc, out);
	if (r == VK_SUCCESS) {
		instance_made(*out);
		x_created(&x_instances, *out);
		wsi_instance_created(*out);
	}
	if (getenv("QUEST1_VKSHIM_DEBUG"))
		fprintf(stderr, "quest1_vkshim: vkCreateInstance = %d, %p\n", r, r == VK_SUCCESS ? (void *)*out : NULL);
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo *ci,
                                                   const VkAllocationCallbacks *alloc, VkDevice *out, VkInstance inst)
{
	VkResult r;
	if (layer_gipa) {
		VkLayerDeviceLink link = {NULL, next_gipa, next_gdpa};
		VkLayerDeviceCreateInfo data = {VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, ci->pNext,
		                                VK_LOADER_DATA_CALLBACK};
		data.u.pfnSetDeviceLoaderData = set_device_data;
		VkLayerDeviceCreateInfo chain = {VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, &data, VK_LAYER_LINK_INFO};
		chain.u.pLayerInfo = &link;
		VkDeviceCreateInfo copy = *ci;
		copy.pNext = &chain;
		PFN_vkCreateDevice create = (PFN_vkCreateDevice)layer_gipa(inst, "vkCreateDevice");
		r = create(pd, &copy, alloc, out);
	} else {
		// Steam's CEF GPU process (it loads no layer) composites the pages in GPU batches of up to ~40 ms (a
		// repaint, e.g. the laser hovering the dashboard). At the default priority (kgsl MED) they share
		// vrcompositor's ring buffer and it misses frames; LOW puts them on the ring below, which vrcompositor
		// preempts. Same as the layer does in the other Steam processes (quest1_compat.c).
		VkDeviceCreateInfo copy = *ci;
		VkDeviceQueueCreateInfo queues[8];
		VkDeviceQueueGlobalPriorityCreateInfoKHR low[8];
		const char *exts[64];
		const char *prog = program_invocation_short_name;
		PFN_vkEnumerateDeviceExtensionProperties enum_exts =
		    (PFN_vkEnumerateDeviceExtensionProperties)next_gipa(inst, "vkEnumerateDeviceExtensionProperties");
		bool have = false;
		uint32_t n = 0;
		VkExtensionProperties props[256];
		if ((!strcmp(prog, "steamwebhelper") || !strcmp(prog, "vrwebhelper")) && !getenv("QUEST1_COMPAT_KEEP_PRIORITY") &&
		    ci->queueCreateInfoCount <= 8 && ci->enabledExtensionCount < 63 && enum_exts &&
		    enum_exts(pd, NULL, &n, NULL) == VK_SUCCESS && n <= 256 && enum_exts(pd, NULL, &n, props) == VK_SUCCESS)
			for (uint32_t i = 0; i < n; i++)
				have |= !strcmp(props[i].extensionName, VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME);
		if (have) {
			bool enabled = false;
			for (uint32_t i = 0; i < ci->enabledExtensionCount; i++) {
				exts[i] = ci->ppEnabledExtensionNames[i];
				enabled |= !strcmp(exts[i], VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME);
			}
			copy.enabledExtensionCount = ci->enabledExtensionCount;
			if (!enabled)
				exts[copy.enabledExtensionCount++] = VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME;
			copy.ppEnabledExtensionNames = exts;
			for (uint32_t i = 0; i < ci->queueCreateInfoCount; i++) {
				queues[i] = ci->pQueueCreateInfos[i];
				bool set = false;
				for (const VkBaseInStructure *p = queues[i].pNext; p; p = p->pNext)
					set |= p->sType == VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_KHR;
				if (set)
					continue;
				low[i] = (VkDeviceQueueGlobalPriorityCreateInfoKHR){
				    VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_KHR, queues[i].pNext,
				    VK_QUEUE_GLOBAL_PRIORITY_LOW_KHR};
				queues[i].pNext = &low[i];
			}
			copy.pQueueCreateInfos = queues;
		}
		r = ((PFN_vkCreateDevice)next_gipa(inst, "vkCreateDevice"))(pd, &copy, alloc, out);
		if (r != VK_SUCCESS && have) // never refused, LOW needs no privilege; but keep the device either way
			r = ((PFN_vkCreateDevice)next_gipa(inst, "vkCreateDevice"))(pd, ci, alloc, out);
	}
	if (r == VK_SUCCESS)
		x_created(&x_devices, *out);
	if (r == VK_SUCCESS && wsi_enabled())
		wsi_device_created(inst, pd, ci, *out, down_gdpa);
	return r;
}

// --- readback memory (QUEST1_VKSHIM_CACHED_READBACK=1, set by steam-webhelper-gpu) --------------------------------
// The Adreno 540 blob lists a HOST_VISIBLE|HOST_CACHED|HOST_COHERENT type (2) that is write-combined in fact (kgsl
// cache mode, test_readback: CPU reads at ~220 MB/s), and a HOST_CACHED non-coherent type (1) that is really cached
// (~4 GB/s, 2 ms to invalidate 8 MB), which it allows for transfer-destination-only buffers. Chromium reads every
// frame of Steam's off-screen pages back through ANGLE (whose allocator prefers HOST_CACHED for that), and copying
// 8 MB out of type 2 took ~36 ms of the VizCompositorThread a frame (2026-11-08). So: type 2 is reported without
// HOST_CACHED, and buffers that may use it may use type 1 too, so that what wants cached memory gets real cached
// memory. ANGLE handles non-coherent memory (flush and invalidate around its maps).
static int cached_type = -1, fake_cached_type = -1; // type 1 and type 2 on the A540, found by their flags
static pthread_once_t cached_once = PTHREAD_ONCE_INIT;
static PFN_vkGetPhysicalDeviceMemoryProperties real_mem_props;

static void cached_init_types(VkPhysicalDevice pd)
{
	const VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, hc = VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
	                            coh = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	PFN_vkGetPhysicalDeviceMemoryProperties get = real_mem_props;
	if (!get)
		get = (PFN_vkGetPhysicalDeviceMemoryProperties)down_gipa(instance_of(pd), "vkGetPhysicalDeviceMemoryProperties");
	VkPhysicalDeviceMemoryProperties mp;
	get(pd, &mp);
	for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
		VkMemoryPropertyFlags f = mp.memoryTypes[i].propertyFlags;
		if ((f & (hv | hc | coh)) == (hv | hc) && cached_type < 0)
			cached_type = (int)i;
		if ((f & (hv | hc | coh)) == (hv | hc | coh) && fake_cached_type < 0)
			fake_cached_type = (int)i;
	}
	if (cached_type < 0 || fake_cached_type < 0)
		cached_type = fake_cached_type = -1;
	fprintf(stderr, "quest1_vkshim[%d]: cached readback memory: type %d (type %d is reported write-combined)\n",
	        (int)getpid(), cached_type, fake_cached_type);
}

static bool cached_readback(void)
{
	static int on = -1;
	if (on < 0) {
		const char *e = getenv("QUEST1_VKSHIM_CACHED_READBACK");
		on = e && *e && strcmp(e, "0") != 0;
	}
	return on;
}

static VkPhysicalDevice cached_pd;
static void cached_init(void) { cached_init_types(cached_pd); }

static void fix_mem_props(VkPhysicalDevice pd, VkPhysicalDeviceMemoryProperties *mp)
{
	cached_pd = pd;
	pthread_once(&cached_once, cached_init);
	if (fake_cached_type >= 0 && (uint32_t)fake_cached_type < mp->memoryTypeCount)
		mp->memoryTypes[fake_cached_type].propertyFlags &= ~VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
}

static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceMemoryProperties(VkPhysicalDevice pd, VkPhysicalDeviceMemoryProperties *mp)
{
	real_mem_props(pd, mp);
	fix_mem_props(pd, mp);
}

static PFN_vkGetPhysicalDeviceMemoryProperties2 real_mem_props2;
static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceMemoryProperties2(VkPhysicalDevice pd, VkPhysicalDeviceMemoryProperties2 *mp)
{
	real_mem_props2(pd, mp);
	fix_mem_props(pd, &mp->memoryProperties);
}

static void fix_bits(uint32_t *bits)
{
	if (cached_type >= 0 && (*bits & (1u << fake_cached_type)))
		*bits |= 1u << cached_type;
}

static PFN_vkGetBufferMemoryRequirements real_buf_reqs;
static VKAPI_ATTR void VKAPI_CALL GetBufferMemoryRequirements(VkDevice d, VkBuffer b, VkMemoryRequirements *r)
{
	real_buf_reqs(d, b, r);
	fix_bits(&r->memoryTypeBits);
}

static PFN_vkGetBufferMemoryRequirements2 real_buf_reqs2, real_buf_reqs2_khr;
static VKAPI_ATTR void VKAPI_CALL GetBufferMemoryRequirements2(VkDevice d, const VkBufferMemoryRequirementsInfo2 *i,
                                                               VkMemoryRequirements2 *r)
{
	real_buf_reqs2(d, i, r);
	fix_bits(&r->memoryRequirements.memoryTypeBits);
}
static VKAPI_ATTR void VKAPI_CALL GetBufferMemoryRequirements2KHR(VkDevice d, const VkBufferMemoryRequirementsInfo2 *i,
                                                                  VkMemoryRequirements2 *r)
{
	real_buf_reqs2_khr(d, i, r);
	fix_bits(&r->memoryRequirements.memoryTypeBits);
}

//! Our wrapper for a memory query when the readback fix is on, else NULL. *real gets the next one.
static PFN_vkVoidFunction cached_proc(const char *name, PFN_vkVoidFunction next)
{
	if (!cached_readback() || !next)
		return NULL;
#define W(n, real, fn)                                                                                                 \
	if (strcmp(name, n) == 0) {                                                                                    \
		real = (__typeof__(real))next;                                                                         \
		return (PFN_vkVoidFunction)fn;                                                                         \
	}
	W("vkGetPhysicalDeviceMemoryProperties", real_mem_props, GetPhysicalDeviceMemoryProperties)
	W("vkGetPhysicalDeviceMemoryProperties2", real_mem_props2, GetPhysicalDeviceMemoryProperties2)
	W("vkGetPhysicalDeviceMemoryProperties2KHR", real_mem_props2, GetPhysicalDeviceMemoryProperties2)
	W("vkGetBufferMemoryRequirements", real_buf_reqs, GetBufferMemoryRequirements)
	W("vkGetBufferMemoryRequirements2", real_buf_reqs2, GetBufferMemoryRequirements2)
	W("vkGetBufferMemoryRequirements2KHR", real_buf_reqs2_khr, GetBufferMemoryRequirements2KHR)
#undef W
	return NULL;
}

// --- render targets that can compress (QUEST1_VKSHIM_NO_MUTABLE=1, set by steam-webhelper-gpu) ------------------------
// ANGLE makes every render target and texture of Chromium's GPU process mutable-format (flags
// VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT, for sRGB views Chromium does not use). The Adreno blob does not compress (UBWC)
// such images, so each of the ~40 render passes of a Steam VR page frame (22 Mpixel, mostly 1920-wide surfaces) moved
// twice the memory: 24 ms of GPU a frame, 11-12 ms without the flag (2026-11-17, uncontended batch times from the kgsl
// trace). Images shared with other processes (external memory) keep their flags: both sides must create them alike.
static bool no_mutable(void)
{
	static int v = -1;
	if (v < 0)
		v = getenv("QUEST1_VKSHIM_NO_MUTABLE") != NULL;
	return v;
}

// The images made without the flag, with their format: a view of one of them in another format is undefined (the
// blob may read compressed memory as plain), so each such view is logged once per format pair.
#define NM_SLOTS 8192
struct nm_entry {
	VkImage img; //!< VK_NULL_HANDLE: slot free
	VkFormat fmt;
	VkDevice dev;
	uint32_t w, h; //!< extent, for a single-level 2D colour image (0: another kind)
};
static struct nm_entry nm_tab[NM_SLOTS];
static pthread_mutex_t nm_lock = PTHREAD_MUTEX_INITIALIZER;

static uint32_t nm_hash(VkImage i)
{
	return (uint32_t)(((uintptr_t)i >> 4) * 2654435761u) % NM_SLOTS;
}

static int nm_find(VkImage i) //!< lock held; -1 if absent
{
	for (uint32_t k = 0, h = nm_hash(i); k < NM_SLOTS; k++) {
		uint32_t s = (h + k) % NM_SLOTS;
		if (nm_tab[s].img == i)
			return (int)s;
		if (nm_tab[s].img == VK_NULL_HANDLE)
			return -1;
	}
	return -1;
}

static void nm_put(struct nm_entry e) //!< lock held
{
	for (uint32_t k = 0, h = nm_hash(e.img); k < NM_SLOTS; k++) {
		uint32_t s = (h + k) % NM_SLOTS;
		if (nm_tab[s].img == VK_NULL_HANDLE || nm_tab[s].img == e.img) {
			nm_tab[s] = e;
			return;
		}
	}
}

static void nm_erase(int s) //!< lock held: the entries after it in its probe chain are put in again
{
	nm_tab[s].img = VK_NULL_HANDLE;
	for (uint32_t j = (uint32_t)(s + 1) % NM_SLOTS; nm_tab[j].img != VK_NULL_HANDLE; j = (j + 1) % NM_SLOTS) {
		struct nm_entry e = nm_tab[j];
		nm_tab[j].img = VK_NULL_HANDLE;
		nm_put(e);
	}
}

//! Log once per (a, b, what) triple.
static void nm_log_once(const char *what, VkFormat a, VkFormat b)
{
	static struct {
		const char *what;
		VkFormat a, b;
	} seen[64];
	static int n;
	pthread_mutex_lock(&nm_lock);
	for (int k = 0; k < n; k++)
		if (seen[k].what == what && seen[k].a == a && seen[k].b == b) {
			pthread_mutex_unlock(&nm_lock);
			return;
		}
	if (n < 64)
		seen[n].what = what, seen[n].a = a, seen[n].b = b, n++;
	pthread_mutex_unlock(&nm_lock);
	fprintf(stderr, "quest1_vkshim[%d]: %s: format %d, then %d\n", (int)getpid(), what, a, b);
}

static PFN_vkCreateImage real_create_image;
static PFN_vkDestroyImage real_destroy_image;
static PFN_vkCreateImageView real_create_image_view;

static VKAPI_ATTR VkResult VKAPI_CALL CreateImageNoMutable(VkDevice d, const VkImageCreateInfo *ci,
                                                           const VkAllocationCallbacks *alloc, VkImage *out)
{
	bool external = false;
	for (const VkBaseInStructure *p = ci->pNext; p; p = p->pNext) {
		external |= p->sType == VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
		if (p->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO) {
			const VkImageFormatListCreateInfo *l = (const VkImageFormatListCreateInfo *)p;
			for (uint32_t k = 0; k < l->viewFormatCount; k++)
				if (l->pViewFormats[k] != ci->format)
					nm_log_once("an image's format list", ci->format, l->pViewFormats[k]);
		}
	}
	if ((ci->flags & VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT) && (ci->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) &&
	    ci->tiling == VK_IMAGE_TILING_OPTIMAL && !external) {
		VkImageCreateInfo c = *ci;
		c.flags &= ~VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
		VkResult r = real_create_image(d, &c, alloc, out);
		if (r == VK_SUCCESS) {
			const bool plain = ci->imageType == VK_IMAGE_TYPE_2D && ci->mipLevels == 1 && ci->arrayLayers == 1 &&
			                   ci->samples == VK_SAMPLE_COUNT_1_BIT;
			pthread_mutex_lock(&nm_lock);
			nm_put((struct nm_entry){*out, ci->format, d, plain ? ci->extent.width : 0, plain ? ci->extent.height : 0});
			pthread_mutex_unlock(&nm_lock);
		}
		return r;
	}
	return real_create_image(d, ci, alloc, out);
}

static VKAPI_ATTR void VKAPI_CALL DestroyImageNoMutable(VkDevice d, VkImage i, const VkAllocationCallbacks *alloc)
{
	if (i != VK_NULL_HANDLE) {
		pthread_mutex_lock(&nm_lock);
		int s = nm_find(i);
		if (s >= 0)
			nm_erase(s);
		pthread_mutex_unlock(&nm_lock);
	}
	real_destroy_image(d, i, alloc);
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateImageViewNoMutable(VkDevice d, const VkImageViewCreateInfo *ci,
                                                               const VkAllocationCallbacks *alloc, VkImageView *out)
{
	pthread_mutex_lock(&nm_lock);
	int s = nm_find(ci->image);
	VkFormat f = s >= 0 ? nm_tab[s].fmt : ci->format;
	pthread_mutex_unlock(&nm_lock);
	if (f != ci->format)
		nm_log_once("a view of an image made without MUTABLE_FORMAT", f, ci->format);
	return real_create_image_view(d, ci, alloc, out);
}

// Readbacks of compressed images. Chromium reads every frame of a Steam VR page back (vkCmdCopyImageToBuffer of the
// 1920x1088 root image, one of the images made compressible above). For a transfer out of a UBWC image the blob
// allocates a staging buffer the size of the image (8,355,840 bytes, kgsl usage "vk_cmdbuffer") and frees it with the
// command buffer: the kernel zeroed and cache-flushed 8 MB a frame, ~15 % of the GPU process's main thread
// (2026-12-03, perf; gone without the option). vkCmdCopyImage into an uncompressed image allocated it the same way;
// vkCmdBlitImage does not. So such a readback is done here in two steps through an image the shim keeps (one per
// device, format and size, created mutable-format, so not compressed): a same-size blit, then that image to the
// buffer. Measured with a page animating (2026-12-03): CopyOutput 10.6-12.0 -> 2.9-3.0 ms of the main thread, the
// change-to-overlay latency median 129 -> 119 ms, colours unchanged.
#define RB_MIN_PIXELS (512u * 512u)
#define RB_MAX 8
static struct {
	VkDevice dev;
	VkFormat fmt;
	uint32_t w, h;
	VkImage img;
	VkDeviceMemory mem;
} rb_tab[RB_MAX];
static int rb_n;
static PFN_vkCmdCopyImageToBuffer real_copy_image_to_buffer;

//! The shim's staging image for (d, fmt, w, h), made on first use; VK_NULL_HANDLE if it can't be (lock held).
static VkImage rb_image(VkDevice d, VkFormat fmt, uint32_t w, uint32_t h)
{
	for (int k = 0; k < rb_n; k++)
		if (rb_tab[k].dev == d && rb_tab[k].fmt == fmt && rb_tab[k].w == w && rb_tab[k].h == h)
			return rb_tab[k].img;
	if (rb_n == RB_MAX)
		return VK_NULL_HANDLE;
	PFN_vkGetImageMemoryRequirements reqs = (PFN_vkGetImageMemoryRequirements)down_gdpa(d, "vkGetImageMemoryRequirements");
	PFN_vkAllocateMemory alloc = (PFN_vkAllocateMemory)down_gdpa(d, "vkAllocateMemory");
	PFN_vkBindImageMemory bind = (PFN_vkBindImageMemory)down_gdpa(d, "vkBindImageMemory");
	PFN_vkFreeMemory free_mem = (PFN_vkFreeMemory)down_gdpa(d, "vkFreeMemory");
	if (!reqs || !alloc || !bind || !free_mem)
		return VK_NULL_HANDLE;
	const VkImageCreateInfo ci = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT, // not compressed by the blob
		.imageType = VK_IMAGE_TYPE_2D,
		.format = fmt,
		.extent = {w, h, 1},
		.mipLevels = 1,
		.arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	VkImage img;
	if (real_create_image(d, &ci, NULL, &img) != VK_SUCCESS)
		return VK_NULL_HANDLE;
	VkMemoryRequirements r;
	reqs(d, img, &r);
	VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size};
	while (ai.memoryTypeIndex < 32 && !(r.memoryTypeBits & (1u << ai.memoryTypeIndex)))
		ai.memoryTypeIndex++;
	VkDeviceMemory mem;
	if (ai.memoryTypeIndex == 32 || alloc(d, &ai, NULL, &mem) != VK_SUCCESS) {
		real_destroy_image(d, img, NULL);
		return VK_NULL_HANDLE;
	}
	if (bind(d, img, mem, 0) != VK_SUCCESS) {
		real_destroy_image(d, img, NULL);
		free_mem(d, mem, NULL);
		return VK_NULL_HANDLE;
	}
	rb_tab[rb_n++] = (__typeof__(rb_tab[0])){d, fmt, w, h, img, mem};
	fprintf(stderr, "quest1_vkshim[%d]: readback staging image %ux%u format %d (%llu bytes)\n", (int)getpid(), w, h,
	        fmt, (unsigned long long)r.size);
	return img;
}

// One step less since 2026-12-23: the blit goes into a linear image laid over the buffer's own memory, when its rows fall
// where the copy would put them. 1920x1088, alone on the GPU: 3.0 -> 0.95 ms, the same bytes; a frame of Steam's page 13.8 ->
// 11.3 ms (docs/steam-gpu.md). The driver
// does not list the cached memory type for a linear image, but takes it, and the pixels are right after the invalidate
// that ANGLE does for that memory anyway. The image lives until the application frees the memory, when the GPU is done with it.
static bool mem_cache_on(void); // vkFreeMemory is ours only with the cache
#define RD_MAX 16
static struct rd_image {
	VkDevice dev;
	VkDeviceMemory mem;
	VkDeviceSize off;
	VkFormat fmt;
	uint32_t w, h;
	VkImage img;
} rd_tab[RD_MAX];
#define RD_BUFS 4096
static struct {
	uint64_t buf; //!< 0: slot free
	VkDeviceMemory mem;
	VkDeviceSize off;
} rd_bufs[RD_BUFS];
#define RD_MEMS 4096
static struct {
	uint64_t mem; //!< 0: slot free
	VkDeviceSize size;
} rd_mems[RD_MEMS]; // the host-visible allocations' sizes come with vkAllocateMemory (mc_AllocateMemory)

static PFN_vkBindBufferMemory rd_real_bind;
static PFN_vkBindBufferMemory2 rd_real_bind2;

// Both tables only remember: a slot taken by another handle just means the two-step readback for the first.
static void rd_bound(VkBuffer b, VkDeviceMemory m, VkDeviceSize off)
{
	pthread_mutex_lock(&nm_lock);
	const uint32_t s = nm_hash((VkImage)b) % RD_BUFS;
	rd_bufs[s] = (__typeof__(rd_bufs[0])){(uint64_t)b, m, off};
	pthread_mutex_unlock(&nm_lock);
}

static VKAPI_ATTR VkResult VKAPI_CALL rd_BindBufferMemory(VkDevice d, VkBuffer b, VkDeviceMemory m, VkDeviceSize off)
{
	const VkResult r = rd_real_bind(d, b, m, off);
	if (r == VK_SUCCESS)
		rd_bound(b, m, off);
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL rd_BindBufferMemory2(VkDevice d, uint32_t n, const VkBindBufferMemoryInfo *bi)
{
	const VkResult r = rd_real_bind2(d, n, bi);
	if (r == VK_SUCCESS)
		for (uint32_t i = 0; i < n; i++)
			rd_bound(bi[i].buffer, bi[i].memory, bi[i].memoryOffset);
	return r;
}

static void rd_memory(VkDeviceMemory m, VkDeviceSize size) //!< an allocation made (size) or handed out again
{
	pthread_mutex_lock(&nm_lock);
	const uint32_t s = nm_hash((VkImage)m) % RD_MEMS;
	rd_mems[s].mem = (uint64_t)m;
	rd_mems[s].size = size;
	pthread_mutex_unlock(&nm_lock);
}

//! The images over memory the application frees (m), or all of the device's (m VK_NULL_HANDLE)
static void rd_forget(VkDevice d, VkDeviceMemory m)
{
	pthread_mutex_lock(&nm_lock);
	for (int k = 0; k < RD_MAX; k++)
		if (rd_tab[k].img != VK_NULL_HANDLE && rd_tab[k].dev == d && (m == VK_NULL_HANDLE || rd_tab[k].mem == m)) {
			real_destroy_image(d, rd_tab[k].img, NULL);
			rd_tab[k].img = VK_NULL_HANDLE;
		}
	const uint32_t s = nm_hash((VkImage)m) % RD_MEMS;
	if (m != VK_NULL_HANDLE && rd_mems[s].mem == (uint64_t)m)
		rd_mems[s].mem = 0;
	pthread_mutex_unlock(&nm_lock);
}

//! The linear image over the buffer's memory for this copy, VK_NULL_HANDLE if it can't be one (lock held).
static VkImage rd_image(const struct nm_entry *e, VkBuffer dst, const VkBufferImageCopy *r)
{
	const uint32_t s = nm_hash((VkImage)dst) % RD_BUFS;
	if (!mem_cache_on() || rd_bufs[s].buf != (uint64_t)dst)
		return VK_NULL_HANDLE;
	const VkDeviceMemory mem = rd_bufs[s].mem;
	const uint32_t ms = nm_hash((VkImage)mem) % RD_MEMS;
	if (rd_mems[ms].mem != (uint64_t)mem ||
	    (e->fmt != VK_FORMAT_B8G8R8A8_UNORM && e->fmt != VK_FORMAT_R8G8B8A8_UNORM))
		return VK_NULL_HANDLE;
	const struct q1_readback q = {r->imageExtent.width, r->imageExtent.height, r->bufferRowLength, r->bufferImageHeight,
	                              rd_bufs[s].off + r->bufferOffset, rd_mems[ms].size};
	int slot = -1;
	for (int k = 0; k < RD_MAX; k++) {
		if (rd_tab[k].img == VK_NULL_HANDLE)
			slot = k;
		else if (rd_tab[k].dev == e->dev && rd_tab[k].mem == mem && rd_tab[k].off == q.offset && rd_tab[k].fmt == e->fmt &&
		         rd_tab[k].w == q.w && rd_tab[k].h == q.h)
			return rd_tab[k].img;
	}
	PFN_vkGetImageMemoryRequirements reqs =
	    (PFN_vkGetImageMemoryRequirements)down_gdpa(e->dev, "vkGetImageMemoryRequirements");
	PFN_vkGetImageSubresourceLayout layout =
	    (PFN_vkGetImageSubresourceLayout)down_gdpa(e->dev, "vkGetImageSubresourceLayout");
	PFN_vkBindImageMemory bind = (PFN_vkBindImageMemory)down_gdpa(e->dev, "vkBindImageMemory");
	if (slot < 0 || !reqs || !layout || !bind)
		return VK_NULL_HANDLE;
	const VkImageCreateInfo ci = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.imageType = VK_IMAGE_TYPE_2D,
		.format = e->fmt,
		.extent = {q.w, q.h, 1},
		.mipLevels = 1,
		.arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_LINEAR,
		.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	VkImage img;
	if (real_create_image(e->dev, &ci, NULL, &img) != VK_SUCCESS)
		return VK_NULL_HANDLE;
	VkMemoryRequirements mr;
	VkSubresourceLayout l;
	reqs(e->dev, img, &mr);
	layout(e->dev, img, &(VkImageSubresource){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0}, &l);
	const bool fits = !l.offset && q1_readback_direct(&q, l.rowPitch, mr.size, mr.alignment);
	static bool said[2];
	if (!said[fits]) {
		said[fits] = true;
		fprintf(stderr, "quest1_vkshim[%d]: readback %ux%u row %u at %llu of %llu: %s\n", (int)getpid(), q.w, q.h,
		        q.row_length, (unsigned long long)q.offset, (unsigned long long)q.memory_size,
		        fits ? "straight into the buffer" : "in two steps");
	}
	if (!fits || bind(e->dev, img, mem, q.offset) != VK_SUCCESS) {
		real_destroy_image(e->dev, img, NULL);
		return VK_NULL_HANDLE;
	}
	rd_tab[slot] = (struct rd_image){e->dev, mem, q.offset, e->fmt, q.w, q.h, img};
	return img;
}

static VKAPI_ATTR void VKAPI_CALL CmdCopyImageToBufferNoMutable(VkCommandBuffer cb, VkImage src, VkImageLayout layout,
                                                               VkBuffer dst, uint32_t n, const VkBufferImageCopy *r)
{
	struct nm_entry e = {0};
	pthread_mutex_lock(&nm_lock);
	int s = nm_find(src);
	if (s >= 0)
		e = nm_tab[s];
	VkImage st = VK_NULL_HANDLE, direct = VK_NULL_HANDLE;
	if (s >= 0 && e.w && (uint64_t)e.w * e.h >= RB_MIN_PIXELS && n >= 1 && n <= 4) {
		bool ok = true;
		for (uint32_t k = 0; k < n; k++)
			ok &= r[k].imageSubresource.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT && r[k].imageSubresource.mipLevel == 0 &&
			      r[k].imageSubresource.baseArrayLayer == 0 && r[k].imageSubresource.layerCount == 1;
		if (ok && n == 1 && r[0].imageExtent.depth == 1)
			direct = rd_image(&e, dst, r);
		if (ok && !direct)
			st = rb_image(e.dev, e.fmt, e.w, e.h);
	}
	pthread_mutex_unlock(&nm_lock);
	static PFN_vkCmdPipelineBarrier barrier;
	static PFN_vkCmdBlitImage copy;
	if ((st || direct) && (!barrier || !copy)) {
		barrier = (PFN_vkCmdPipelineBarrier)down_gdpa(e.dev, "vkCmdPipelineBarrier");
		copy = (PFN_vkCmdBlitImage)down_gdpa(e.dev, "vkCmdBlitImage");
	}
	if (direct && barrier && copy) {
		const VkImageMemoryBarrier b = {
			.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
			.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
			.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
			.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			.image = direct,
			.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
		};
		barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
		const VkOffset3D o = r[0].imageOffset;
		const int32_t w = (int32_t)r[0].imageExtent.width, h = (int32_t)r[0].imageExtent.height;
		const VkImageBlit c = {r[0].imageSubresource, {o, {o.x + w, o.y + h, 1}},
		                       {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {w, h, 1}}};
		copy(cb, src, layout, direct, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c, VK_FILTER_NEAREST);
		return; // the application's own barrier makes the memory's writes visible to the host
	}
	if (!st || !barrier || !copy) {
		real_copy_image_to_buffer(cb, src, layout, dst, n, r);
		return;
	}
	// The staging image is shared by every such copy: the barrier before also waits for the previous readback's
	// transfer from it (barriers order against all earlier commands of the queue).
	VkImageMemoryBarrier b = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.srcAccessMask = 0,
		.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
		.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
		.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = st,
		.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
	};
	barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
	VkImageBlit c[4];
	VkBufferImageCopy rr[4];
	for (uint32_t k = 0; k < n; k++) {
		const VkOffset3D o = r[k].imageOffset,
		                 e1 = {o.x + (int32_t)r[k].imageExtent.width, o.y + (int32_t)r[k].imageExtent.height, o.z + 1};
		c[k] = (VkImageBlit){r[k].imageSubresource, {o, e1}, r[k].imageSubresource, {o, e1}};
		rr[k] = r[k];
	}
	copy(cb, src, layout, st, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, n, c, VK_FILTER_NEAREST);
	b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
	real_copy_image_to_buffer(cb, st, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, n, rr);
}

//! Our image entry points when the option is on, else NULL. *real gets the next one.
static PFN_vkVoidFunction no_mutable_proc(const char *name, PFN_vkVoidFunction next)
{
	if (!no_mutable() || !next)
		return NULL;
	if (strcmp(name, "vkCreateImage") == 0) {
		real_create_image = (PFN_vkCreateImage)next;
		return (PFN_vkVoidFunction)CreateImageNoMutable;
	}
	if (strcmp(name, "vkDestroyImage") == 0) {
		real_destroy_image = (PFN_vkDestroyImage)next;
		return (PFN_vkVoidFunction)DestroyImageNoMutable;
	}
	if (strcmp(name, "vkCreateImageView") == 0) {
		real_create_image_view = (PFN_vkCreateImageView)next;
		return (PFN_vkVoidFunction)CreateImageViewNoMutable;
	}
	if (strcmp(name, "vkBindBufferMemory") == 0) {
		rd_real_bind = (PFN_vkBindBufferMemory)next;
		return (PFN_vkVoidFunction)rd_BindBufferMemory;
	}
	if (strcmp(name, "vkBindBufferMemory2") == 0 || strcmp(name, "vkBindBufferMemory2KHR") == 0) {
		rd_real_bind2 = (PFN_vkBindBufferMemory2)next;
		return (PFN_vkVoidFunction)rd_BindBufferMemory2;
	}
	if (strcmp(name, "vkCmdCopyImageToBuffer") == 0) {
		real_copy_image_to_buffer = (PFN_vkCmdCopyImageToBuffer)next;
		return (PFN_vkVoidFunction)CmdCopyImageToBufferNoMutable;
	}
	return NULL;
}

// --- device memory cache (QUEST1_VKSHIM_MEM_CACHE=1, set by steam-webhelper-gpu) ---------------------------------------
// Chromium reads each frame of Steam's VR pages back through a new 8.3 MB (1920x1080x4) buffer: vkAllocateMemory takes
// 6-12 ms of the GPU process's main thread (the kernel zeroes the pages and invalidates the CPU cache over them), the
// free another 1-2 ms, and 4 MB allocations take 3-6 ms, every frame (2026-11-17, 3 s of the shim's trace: 43
// allocations, 6.8 ms on average): about a third of the CPU a frame costs there. Freed allocations of 1 MB or more
// that nothing special was chained to are kept for the next allocation of the same device, size and type (at most
// MC_PER_KEY of each, MC_TOTAL bytes, dropped after MC_IDLE_S seconds without use). The caller has freed them, so
// the GPU is done with them; they come back unmapped and not zeroed (Vulkan promises neither).
#define MC_MIN (1u << 20)
#define MC_PER_KEY 4
#define MC_TOTAL (48u << 20)
#define MC_IDLE_S 3
#define MC_SLOTS 4096

static bool mem_cache_on(void)
{
	static int v = -1;
	if (v < 0)
		v = getenv("QUEST1_VKSHIM_MEM_CACHE") != NULL;
	return v;
}

static struct mc_entry {
	VkDeviceMemory m; //!< VK_NULL_HANDLE: slot free
	VkDevice dev;
	VkDeviceSize size;
	uint32_t type;
	bool mapped; //!< the caller mapped it and has not unmapped it
	bool cached; //!< sitting in the cache, not owned by the caller
	time_t since;
} mc_tab[MC_SLOTS];
static pthread_mutex_t mc_lock = PTHREAD_MUTEX_INITIALIZER;
static VkDeviceSize mc_cached_bytes;
static bool mc_thread_started;
static PFN_vkAllocateMemory mc_real_alloc;
static PFN_vkFreeMemory mc_real_free;
static PFN_vkMapMemory mc_real_map;
static PFN_vkUnmapMemory mc_real_unmap;

static uint32_t mc_hash(VkDeviceMemory m)
{
	return (uint32_t)(((uintptr_t)m >> 4) * 2654435761u) % MC_SLOTS;
}

static struct mc_entry *mc_find(VkDeviceMemory m)
{
	for (uint32_t i = 0, h = mc_hash(m); i < MC_SLOTS; i++) {
		struct mc_entry *e = &mc_tab[(h + i) % MC_SLOTS];
		if (e->m == m)
			return e;
		if (e->m == VK_NULL_HANDLE)
			return NULL;
	}
	return NULL;
}

//! The slot a new entry for m goes in (linear probing).
static struct mc_entry *mc_slot(VkDeviceMemory m)
{
	for (uint32_t i = 0, h = mc_hash(m); i < MC_SLOTS; i++) {
		struct mc_entry *e = &mc_tab[(h + i) % MC_SLOTS];
		if (e->m == VK_NULL_HANDLE || e->m == m)
			return e;
	}
	return NULL;
}

//! Forget the entry in slot e (lock held): the entries after it in its probe chain are put in again.
static void mc_erase(struct mc_entry *e)
{
	e->m = VK_NULL_HANDLE;
	for (uint32_t j = (uint32_t)(e - mc_tab + 1) % MC_SLOTS; mc_tab[j].m != VK_NULL_HANDLE; j = (j + 1) % MC_SLOTS) {
		struct mc_entry t = mc_tab[j];
		mc_tab[j].m = VK_NULL_HANDLE;
		struct mc_entry *n = mc_slot(t.m);
		if (n)
			*n = t;
	}
}

//! Really free the cached entries idle for more than `idle` seconds (lock held).
static void mc_purge(time_t idle)
{
	time_t now = time(NULL);
	for (uint32_t i = 0; i < MC_SLOTS; i++) {
		struct mc_entry *e = &mc_tab[i];
		if (e->m != VK_NULL_HANDLE && e->cached && now - e->since > idle) {
			mc_real_free(e->dev, e->m, NULL);
			mc_cached_bytes -= e->size;
			mc_erase(e);
			i = (uint32_t)-1; // entries moved: start again
		}
	}
}

static void *mc_thread(void *arg)
{
	for (;;) {
		sleep(1);
		pthread_mutex_lock(&mc_lock);
		mc_purge(MC_IDLE_S);
		pthread_mutex_unlock(&mc_lock);
	}
	return arg;
}

static VKAPI_ATTR VkResult VKAPI_CALL mc_AllocateMemory(VkDevice d, const VkMemoryAllocateInfo *ai,
                                                        const VkAllocationCallbacks *alloc, VkDeviceMemory *out)
{
	if (ai->pNext || alloc || ai->allocationSize < MC_MIN) {
		const VkResult r = mc_real_alloc(d, ai, alloc, out);
		if (r == VK_SUCCESS && ai->allocationSize >= MC_MIN)
			rd_memory(*out, ai->allocationSize);
		return r;
	}
	pthread_mutex_lock(&mc_lock);
	for (uint32_t i = 0; i < MC_SLOTS; i++) {
		struct mc_entry *e = &mc_tab[i];
		if (e->m != VK_NULL_HANDLE && e->cached && e->dev == d && e->size == ai->allocationSize &&
		    e->type == ai->memoryTypeIndex) {
			e->cached = false;
			mc_cached_bytes -= e->size;
			*out = e->m;
			pthread_mutex_unlock(&mc_lock);
			rd_memory(*out, ai->allocationSize);
			return VK_SUCCESS;
		}
	}
	pthread_mutex_unlock(&mc_lock);
	VkResult r = mc_real_alloc(d, ai, alloc, out);
	if (r == VK_SUCCESS) {
		pthread_mutex_lock(&mc_lock);
		struct mc_entry *e = mc_slot(*out);
		if (e)
			*e = (struct mc_entry){*out, d, ai->allocationSize, ai->memoryTypeIndex, false, false, 0};
		pthread_mutex_unlock(&mc_lock);
		rd_memory(*out, ai->allocationSize);
	}
	return r;
}

static VKAPI_ATTR void VKAPI_CALL mc_FreeMemory(VkDevice d, VkDeviceMemory m, const VkAllocationCallbacks *alloc)
{
	if (m != VK_NULL_HANDLE && real_destroy_image)
		rd_forget(d, m); // before it can be handed out again
	if (m == VK_NULL_HANDLE || alloc) {
		mc_real_free(d, m, alloc);
		return;
	}
	pthread_mutex_lock(&mc_lock);
	struct mc_entry *e = mc_find(m);
	if (e && !e->cached) {
		int same = 0;
		for (uint32_t i = 0; i < MC_SLOTS; i++)
			same += mc_tab[i].m != VK_NULL_HANDLE && mc_tab[i].cached && mc_tab[i].dev == d &&
			        mc_tab[i].size == e->size && mc_tab[i].type == e->type;
		if (same < MC_PER_KEY && mc_cached_bytes + e->size <= MC_TOTAL) {
			if (e->mapped)
				mc_real_unmap(d, m);
			e->mapped = false;
			e->cached = true;
			e->since = time(NULL);
			mc_cached_bytes += e->size;
			if (!mc_thread_started) {
				pthread_t t;
				if (pthread_create(&t, NULL, mc_thread, NULL) == 0) {
					pthread_detach(t);
					mc_thread_started = true;
				}
			}
			pthread_mutex_unlock(&mc_lock);
			return;
		}
		mc_erase(e); // not kept: forget it, free it below
	}
	pthread_mutex_unlock(&mc_lock);
	mc_real_free(d, m, alloc);
}

static VKAPI_ATTR VkResult VKAPI_CALL mc_MapMemory(VkDevice d, VkDeviceMemory m, VkDeviceSize off, VkDeviceSize sz,
                                                   VkMemoryMapFlags f, void **pp)
{
	VkResult r = mc_real_map(d, m, off, sz, f, pp);
	if (r == VK_SUCCESS) {
		pthread_mutex_lock(&mc_lock);
		struct mc_entry *e = mc_find(m);
		if (e)
			e->mapped = true;
		pthread_mutex_unlock(&mc_lock);
	}
	return r;
}

static VKAPI_ATTR void VKAPI_CALL mc_UnmapMemory(VkDevice d, VkDeviceMemory m)
{
	pthread_mutex_lock(&mc_lock);
	struct mc_entry *e = mc_find(m);
	if (e)
		e->mapped = false;
	pthread_mutex_unlock(&mc_lock);
	mc_real_unmap(d, m);
}

//! Our memory entry points when the cache is on, else NULL. *real gets the next one.
static PFN_vkVoidFunction mem_cache_proc(const char *name, PFN_vkVoidFunction next)
{
	if (!mem_cache_on() || !next)
		return NULL;
#define W(n, real, fn)                                                                                                 \
	if (strcmp(name, n) == 0) {                                                                                    \
		real = (__typeof__(real))next;                                                                         \
		return (PFN_vkVoidFunction)fn;                                                                         \
	}
	W("vkAllocateMemory", mc_real_alloc, mc_AllocateMemory)
	W("vkFreeMemory", mc_real_free, mc_FreeMemory)
	W("vkMapMemory", mc_real_map, mc_MapMemory)
	W("vkUnmapMemory", mc_real_unmap, mc_UnmapMemory)
#undef W
	return NULL;
}

// What the shim keeps for a device goes with it (called by the WSI's vkDestroyDevice, before the driver's). Until
// 2026-12-12 (review) the memory cache kept the device's freed memory and freed it on the dead device up to 3 s later,
// and the readback staging images and the image table stayed: a new device with the same handle could be handed them.
void shim_device_destroyed(VkDevice device)
{
	q1_bc_device_destroyed(device);
	pthread_mutex_lock(&mc_lock);
	for (uint32_t i = 0; i < MC_SLOTS; i++) {
		struct mc_entry *e = &mc_tab[i];
		if (e->m != VK_NULL_HANDLE && e->dev == device) {
			if (e->cached) {
				mc_real_free(device, e->m, NULL);
				mc_cached_bytes -= e->size;
			}
			mc_erase(e);
			i = (uint32_t)-1; // entries moved: start again
		}
	}
	pthread_mutex_unlock(&mc_lock);
	if (real_destroy_image)
		rd_forget(device, VK_NULL_HANDLE);
	pthread_mutex_lock(&nm_lock);
	PFN_vkFreeMemory free_mem = (PFN_vkFreeMemory)down_gdpa(device, "vkFreeMemory");
	for (int k = 0; k < rb_n;) {
		if (rb_tab[k].dev != device) {
			k++;
			continue;
		}
		if (real_destroy_image)
			real_destroy_image(device, rb_tab[k].img, NULL);
		if (free_mem)
			free_mem(device, rb_tab[k].mem, NULL);
		rb_tab[k] = rb_tab[--rb_n];
	}
	for (uint32_t s = 0; s < NM_SLOTS; s++)
		if (nm_tab[s].img != VK_NULL_HANDLE && nm_tab[s].dev == device) {
			nm_erase((int)s);
			s = (uint32_t)-1; // entries moved: start again
		}
	pthread_mutex_unlock(&nm_lock);
}

// --- device extensions ANGLE requires and the Adreno 540 blob lacks -------------------------------------------------------
// Chromium 157's ANGLE (2026-12-05: the Flatpak Chromium's GPU process on the Adreno) gives no OpenGL ES context at
// all without VK_KHR_image_format_list ("does not meet ANGLE's minimum requirements"), and OpenGL ES 2.0 only, which
// Chromium no longer takes, without VK_EXT_provoking_vertex (getMaxSupportedESVersion; older ANGLEs, Steam's CEF
// among them, rewrote the draws instead). Both are reported here and never enabled on the driver:
//  - VK_KHR_image_format_list only lists the formats an image's views will have, a hint a driver may use or not;
//  - VK_EXT_provoking_vertex is reported with provokingVertexLast and drawn with Vulkan's first-vertex convention:
//    only `flat` varyings that differ within one primitive come out otherwise (from its first vertex instead of its
//    last). Chromium's compositor and Skia give such varyings the same value on every vertex; a WebGL page that
//    relies on the last vertex's value shows that primitive in another colour.
// Their structures are unlinked from what goes down (the caller's chain, put back after the call) and filled in
// what comes back. Only with QUEST1_VKSHIM_EMULATE=1 (Flatpak apps, device/holo-flatpak-gpu.sh): Steam's CEF has its
// own ways around them and keeps the driver's list.
enum { EMU_FORMAT_LIST, EMU_PROVOKING_VERTEX, EMU_COUNT };
static const struct { const char *name; uint32_t spec; } emu_ext[EMU_COUNT] = {
    {VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME, VK_KHR_IMAGE_FORMAT_LIST_SPEC_VERSION},
    {VK_EXT_PROVOKING_VERTEX_EXTENSION_NAME, VK_EXT_PROVOKING_VERTEX_SPEC_VERSION},
};
static int emu_driver_has[EMU_COUNT] = {-1, -1}; // -1: not asked yet
static pthread_mutex_t emu_lock = PTHREAD_MUTEX_INITIALIZER;
static PFN_vkEnumerateDeviceExtensionProperties emu_real_enum;

static void emu_query(VkPhysicalDevice pd)
{
	pthread_mutex_lock(&emu_lock);
	if (emu_driver_has[0] < 0) {
		PFN_vkEnumerateDeviceExtensionProperties e = emu_real_enum;
		if (!e)
			e = (PFN_vkEnumerateDeviceExtensionProperties)down_gipa(instance_of(pd), "vkEnumerateDeviceExtensionProperties");
		uint32_t n = 0;
		VkExtensionProperties p[256];
		if (e && e(pd, NULL, &n, NULL) == VK_SUCCESS && n <= 256 && e(pd, NULL, &n, p) >= 0) {
			for (int k = 0; k < EMU_COUNT; k++) {
				emu_driver_has[k] = 0;
				for (uint32_t i = 0; i < n; i++)
					emu_driver_has[k] |= !strcmp(p[i].extensionName, emu_ext[k].name);
			}
		}
	}
	pthread_mutex_unlock(&emu_lock);
}

static bool emu_enabled(void)
{
	static int v = -1;
	if (v < 0) {
		const char *e = getenv("QUEST1_VKSHIM_EMULATE");
		v = e && *e && strcmp(e, "0") != 0;
	}
	return v;
}

//! The extension is ours to report (the driver lacks it). Known once a physical device was asked.
static bool emu_on(int k) { return emu_driver_has[k] == 0 && emu_enabled(); }

static VKAPI_ATTR VkResult VKAPI_CALL EmuEnumerateDeviceExtensionProperties(VkPhysicalDevice pd, const char *layer,
                                                                            uint32_t *count, VkExtensionProperties *props)
{
	if (layer)
		return emu_real_enum(pd, layer, count, props);
	emu_query(pd);
	uint32_t n = 0;
	VkResult r = emu_real_enum(pd, NULL, &n, NULL);
	if (r != VK_SUCCESS)
		return r;
	VkExtensionProperties *all = calloc(n + EMU_COUNT, sizeof(*all));
	if (!all)
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	r = emu_real_enum(pd, NULL, &n, all);
	if (r < 0) {
		free(all);
		return r;
	}
	for (int k = 0; k < EMU_COUNT; k++)
		if (emu_on(k)) {
			snprintf(all[n].extensionName, sizeof(all[n].extensionName), "%s", emu_ext[k].name);
			all[n++].specVersion = emu_ext[k].spec;
		}
	if (!props) {
		*count = n;
		r = VK_SUCCESS;
	} else {
		uint32_t m = *count < n ? *count : n;
		memcpy(props, all, m * sizeof(*props));
		*count = m;
		r = m < n ? VK_INCOMPLETE : VK_SUCCESS;
	}
	free(all);
	return r;
}

// A structure taken out of a chain for the call below, then put back: the caller's chain is the caller's.
struct emu_cut {
	VkBaseOutStructure *prev, *node;
};

static struct emu_cut emu_unlink(const void *owner, VkStructureType type)
{
	struct emu_cut c = {NULL, NULL};
	for (VkBaseOutStructure *prev = (VkBaseOutStructure *)owner; prev && prev->pNext; prev = prev->pNext)
		if (prev->pNext->sType == type) {
			c.prev = prev;
			c.node = prev->pNext;
			prev->pNext = c.node->pNext;
			break;
		}
	return c;
}

static void emu_relink(struct emu_cut c)
{
	if (c.prev)
		c.prev->pNext = c.node;
}

static PFN_vkCreateImage emu_real_create_image;

static VKAPI_ATTR VkResult VKAPI_CALL EmuCreateImage(VkDevice d, const VkImageCreateInfo *ci,
                                                     const VkAllocationCallbacks *alloc, VkImage *out)
{
	if (!emu_on(EMU_FORMAT_LIST))
		return emu_real_create_image(d, ci, alloc, out);
	struct emu_cut c = emu_unlink(ci, VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO);
	VkResult r = emu_real_create_image(d, ci, alloc, out);
	emu_relink(c);
	return r;
}

static PFN_vkGetPhysicalDeviceImageFormatProperties2 emu_real_ifp2;

static VKAPI_ATTR VkResult VKAPI_CALL EmuGetPhysicalDeviceImageFormatProperties2(
    VkPhysicalDevice pd, const VkPhysicalDeviceImageFormatInfo2 *info, VkImageFormatProperties2 *props)
{
	if (!emu_on(EMU_FORMAT_LIST))
		return emu_real_ifp2(pd, info, props);
	struct emu_cut c = emu_unlink(info, VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO);
	VkResult r = emu_real_ifp2(pd, info, props);
	emu_relink(c);
	return r;
}

static PFN_vkGetPhysicalDeviceFeatures2 emu_real_features2;

static VKAPI_ATTR void VKAPI_CALL EmuGetPhysicalDeviceFeatures2(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2 *f)
{
	emu_query(pd);
	if (!emu_on(EMU_PROVOKING_VERTEX)) {
		emu_real_features2(pd, f);
		return;
	}
	struct emu_cut c = emu_unlink(f, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT);
	emu_real_features2(pd, f);
	emu_relink(c);
	if (c.node) {
		VkPhysicalDeviceProvokingVertexFeaturesEXT *pv = (VkPhysicalDeviceProvokingVertexFeaturesEXT *)c.node;
		pv->provokingVertexLast = VK_TRUE;
		pv->transformFeedbackPreservesProvokingVertex = VK_FALSE;
	}
}

static PFN_vkGetPhysicalDeviceProperties2 emu_real_properties2;

static VKAPI_ATTR void VKAPI_CALL EmuGetPhysicalDeviceProperties2(VkPhysicalDevice pd, VkPhysicalDeviceProperties2 *p)
{
	emu_query(pd);
	if (!emu_on(EMU_PROVOKING_VERTEX)) {
		emu_real_properties2(pd, p);
		return;
	}
	struct emu_cut c = emu_unlink(p, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_PROPERTIES_EXT);
	emu_real_properties2(pd, p);
	emu_relink(c);
	if (c.node) {
		VkPhysicalDeviceProvokingVertexPropertiesEXT *pv = (VkPhysicalDeviceProvokingVertexPropertiesEXT *)c.node;
		pv->provokingVertexModePerPipeline = VK_FALSE;
		pv->transformFeedbackPreservesTriangleFanProvokingVertex = VK_FALSE;
	}
}

static PFN_vkCreateGraphicsPipelines emu_real_create_pipelines;

static VKAPI_ATTR VkResult VKAPI_CALL EmuCreateGraphicsPipelines(VkDevice d, VkPipelineCache cache, uint32_t n,
                                                                 const VkGraphicsPipelineCreateInfo *ci,
                                                                 const VkAllocationCallbacks *alloc, VkPipeline *out)
{
	if (!emu_on(EMU_PROVOKING_VERTEX) || n > 64)
		return emu_real_create_pipelines(d, cache, n, ci, alloc, out);
	struct emu_cut c[64];
	for (uint32_t i = 0; i < n; i++)
		c[i] = emu_unlink(ci[i].pRasterizationState,
		                  VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_PROVOKING_VERTEX_STATE_CREATE_INFO_EXT);
	VkResult r = emu_real_create_pipelines(d, cache, n, ci, alloc, out);
	for (uint32_t i = 0; i < n; i++)
		emu_relink(c[i]);
	return r;
}

//! The emulated extensions' entry points in place of `next`, or `next`.
static PFN_vkVoidFunction emu_proc(const char *name, PFN_vkVoidFunction next)
{
	if (!next || !emu_enabled() || (emu_driver_has[0] == 1 && emu_driver_has[1] == 1))
		return next;
#define E(n, real, fn)                                                                                                 \
	if (!strcmp(name, n)) {                                                                                        \
		real = (__typeof__(real))next;                                                                          \
		return (PFN_vkVoidFunction)fn;                                                                         \
	}
	E("vkEnumerateDeviceExtensionProperties", emu_real_enum, EmuEnumerateDeviceExtensionProperties)
	E("vkCreateImage", emu_real_create_image, EmuCreateImage)
	E("vkGetPhysicalDeviceImageFormatProperties2", emu_real_ifp2, EmuGetPhysicalDeviceImageFormatProperties2)
	E("vkGetPhysicalDeviceImageFormatProperties2KHR", emu_real_ifp2, EmuGetPhysicalDeviceImageFormatProperties2)
	E("vkGetPhysicalDeviceFeatures2", emu_real_features2, EmuGetPhysicalDeviceFeatures2)
	E("vkGetPhysicalDeviceFeatures2KHR", emu_real_features2, EmuGetPhysicalDeviceFeatures2)
	E("vkGetPhysicalDeviceProperties2", emu_real_properties2, EmuGetPhysicalDeviceProperties2)
	E("vkGetPhysicalDeviceProperties2KHR", emu_real_properties2, EmuGetPhysicalDeviceProperties2)
	E("vkCreateGraphicsPipelines", emu_real_create_pipelines, EmuCreateGraphicsPipelines)
#undef E
	return next;
}

// 2026-12-27: 32-bit Wine maps Vulkan memory and then rejects any pointer above 4 GB
// ("returned mapping ... does not fit 32-bit pointer"). The Adreno 540 blob returns
// pointers around 0x7d00000000 and has neither VK_KHR_map_memory2 nor
// VK_EXT_map_memory_placed. Wine uses those two to map at an address it reserved in
// the 32-bit half. The blob's host-visible mapping can be moved with mremap: a 64 KB
// mapping moved to 0x20000000, written, and moved back. Report the extensions and
// place the mapping at the address Wine reserved.
// 2026-12-27: only Wine asks for this. Advertised to every loader of the shim, an engine
// that sees VK_EXT_map_memory_placed may take a path this driver never ran, and each
// vkAllocateMemory of vrcompositor's walked the slot table. placed_enabled() keeps it
// to a process with WINEPREFIX, which Proton sets, or to QUEST1_VKSHIM_PLACED=1.
#define PLACED_SLOTS 8192
struct placed_mem {
	VkDeviceMemory mem;
	VkDeviceSize size;
	VkDeviceSize span;
	void *placed;
	void *original;
};
static struct placed_mem placed_tab[PLACED_SLOTS];
static pthread_mutex_t placed_lock = PTHREAD_MUTEX_INITIALIZER;
static int placed_driver_has_map2 = -1;
static int placed_driver_has_placed = -1;
static PFN_vkEnumerateDeviceExtensionProperties placed_next_enum;
static PFN_vkGetPhysicalDeviceFeatures2 placed_next_features;
static PFN_vkGetPhysicalDeviceProperties2 placed_next_properties;
static PFN_vkAllocateMemory placed_next_alloc;
static PFN_vkFreeMemory placed_next_free;

static VkDeviceSize placed_page_up(VkDeviceSize n)
{
	long page = sysconf(_SC_PAGESIZE);
	return (n + (VkDeviceSize)page - 1) & ~((VkDeviceSize)page - 1);
}

static void placed_query(VkPhysicalDevice pd)
{
	pthread_mutex_lock(&placed_lock);
	if (placed_driver_has_map2 < 0) {
		PFN_vkEnumerateDeviceExtensionProperties e =
		    (PFN_vkEnumerateDeviceExtensionProperties)down_gipa(instance_of(pd), "vkEnumerateDeviceExtensionProperties");
		uint32_t n = 0;
		VkExtensionProperties *p = NULL;
		placed_driver_has_map2 = 0;
		placed_driver_has_placed = 0;
		if (e && e(pd, NULL, &n, NULL) == VK_SUCCESS && n && (p = calloc(n, sizeof(*p))) && e(pd, NULL, &n, p) >= 0) {
			for (uint32_t i = 0; i < n; i++) {
				placed_driver_has_map2 |= !strcmp(p[i].extensionName, VK_KHR_MAP_MEMORY_2_EXTENSION_NAME);
				placed_driver_has_placed |= !strcmp(p[i].extensionName, VK_EXT_MAP_MEMORY_PLACED_EXTENSION_NAME);
			}
		}
		free(p);
	}
	pthread_mutex_unlock(&placed_lock);
}

static int placed_enabled(void)
{
	static int v = -1;
	if (v < 0) {
		const char *e = getenv("QUEST1_VKSHIM_PLACED");
		if (e && *e)
			v = strcmp(e, "0") != 0;
		else {
			const char *wine = getenv("WINEPREFIX");
			v = wine && *wine;
		}
	}
	return v;
}

static int placed_needed(void)
{
	if (!placed_enabled())
		return 0;
	// Unknown until the first enumeration: the hooks have to be in place for that call.
	return placed_driver_has_map2 != 1 || placed_driver_has_placed != 1;
}

static struct placed_mem *placed_find(VkDeviceMemory mem)
{
	for (uint32_t i = 0; i < PLACED_SLOTS; i++)
		if (placed_tab[i].mem == mem)
			return &placed_tab[i];
	return NULL;
}

static struct placed_mem *placed_slot(VkDeviceMemory mem)
{
	struct placed_mem *free_slot = NULL;
	for (uint32_t i = 0; i < PLACED_SLOTS; i++) {
		if (placed_tab[i].mem == mem)
			return &placed_tab[i];
		if (!free_slot && placed_tab[i].mem == VK_NULL_HANDLE)
			free_slot = &placed_tab[i];
	}
	return free_slot;
}

static VKAPI_ATTR VkResult VKAPI_CALL PlacedEnumerateDeviceExtensionProperties(VkPhysicalDevice pd, const char *layer,
                                                                              uint32_t *count, VkExtensionProperties *props)
{
	PFN_vkEnumerateDeviceExtensionProperties down = placed_next_enum;
	if (!down)
		down = (PFN_vkEnumerateDeviceExtensionProperties)down_gipa(instance_of(pd), "vkEnumerateDeviceExtensionProperties");
	if (layer)
		return down(pd, layer, count, props);
	placed_query(pd);
	uint32_t n = 0;
	VkResult r = down(pd, NULL, &n, NULL);
	if (r != VK_SUCCESS)
		return r;
	uint32_t extra = (placed_driver_has_map2 ? 0 : 1) + (placed_driver_has_placed ? 0 : 1);
	VkExtensionProperties *all = calloc(n + extra, sizeof(*all));
	if (!all)
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	r = down(pd, NULL, &n, all);
	if (r < 0) {
		free(all);
		return r;
	}
	if (!placed_driver_has_map2) {
		snprintf(all[n].extensionName, sizeof(all[n].extensionName), "%s", VK_KHR_MAP_MEMORY_2_EXTENSION_NAME);
		all[n++].specVersion = VK_KHR_MAP_MEMORY_2_SPEC_VERSION;
	}
	if (!placed_driver_has_placed) {
		snprintf(all[n].extensionName, sizeof(all[n].extensionName), "%s", VK_EXT_MAP_MEMORY_PLACED_EXTENSION_NAME);
		all[n++].specVersion = VK_EXT_MAP_MEMORY_PLACED_SPEC_VERSION;
	}
	if (!props) {
		*count = n;
		r = VK_SUCCESS;
	} else {
		uint32_t m = *count < n ? *count : n;
		memcpy(props, all, m * sizeof(*props));
		*count = m;
		r = m < n ? VK_INCOMPLETE : VK_SUCCESS;
	}
	free(all);
	return r;
}

static void placed_fill_features(VkPhysicalDeviceFeatures2 *f)
{
	for (VkBaseOutStructure *s = (VkBaseOutStructure *)f; s; s = s->pNext)
		if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT) {
			VkPhysicalDeviceMapMemoryPlacedFeaturesEXT *pf = (VkPhysicalDeviceMapMemoryPlacedFeaturesEXT *)s;
			pf->memoryMapPlaced = VK_TRUE;
			pf->memoryMapRangePlaced = VK_FALSE;
			pf->memoryUnmapReserve = VK_TRUE;
		}
}

static void placed_fill_properties(VkPhysicalDeviceProperties2 *p)
{
	for (VkBaseOutStructure *s = (VkBaseOutStructure *)p; s; s = s->pNext)
		if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_PROPERTIES_EXT) {
			VkPhysicalDeviceMapMemoryPlacedPropertiesEXT *pp = (VkPhysicalDeviceMapMemoryPlacedPropertiesEXT *)s;
			pp->minPlacedMemoryMapAlignment = (VkDeviceSize)sysconf(_SC_PAGESIZE);
		}
}

static VKAPI_ATTR void VKAPI_CALL PlacedGetPhysicalDeviceFeatures2(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2 *f)
{
	placed_query(pd);
	struct emu_cut cut = {NULL, NULL};
	if (!placed_driver_has_placed)
		cut = emu_unlink(f, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT);
	PFN_vkGetPhysicalDeviceFeatures2 down = placed_next_features;
	if (!down)
		down = (PFN_vkGetPhysicalDeviceFeatures2)down_gipa(instance_of(pd), "vkGetPhysicalDeviceFeatures2");
	if (!down)
		down = (PFN_vkGetPhysicalDeviceFeatures2)down_gipa(instance_of(pd), "vkGetPhysicalDeviceFeatures2KHR");
	if (down)
		down(pd, f);
	emu_relink(cut);
	if (!placed_driver_has_placed)
		placed_fill_features(f);
}

static VKAPI_ATTR void VKAPI_CALL PlacedGetPhysicalDeviceProperties2(VkPhysicalDevice pd, VkPhysicalDeviceProperties2 *p)
{
	placed_query(pd);
	struct emu_cut cut = {NULL, NULL};
	if (!placed_driver_has_placed)
		cut = emu_unlink(p, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_PROPERTIES_EXT);
	PFN_vkGetPhysicalDeviceProperties2 down = placed_next_properties;
	if (!down)
		down = (PFN_vkGetPhysicalDeviceProperties2)down_gipa(instance_of(pd), "vkGetPhysicalDeviceProperties2");
	if (!down)
		down = (PFN_vkGetPhysicalDeviceProperties2)down_gipa(instance_of(pd), "vkGetPhysicalDeviceProperties2KHR");
	if (down)
		down(pd, p);
	emu_relink(cut);
	if (!placed_driver_has_placed)
		placed_fill_properties(p);
}

static VKAPI_ATTR VkResult VKAPI_CALL PlacedAllocateMemory(VkDevice d, const VkMemoryAllocateInfo *ai,
                                                           const VkAllocationCallbacks *alloc, VkDeviceMemory *out)
{
	PFN_vkAllocateMemory down = placed_next_alloc;
	if (!down)
		down = (PFN_vkAllocateMemory)down_gdpa(d, "vkAllocateMemory");
	VkResult r = down(d, ai, alloc, out);
	if (r == VK_SUCCESS) {
		pthread_mutex_lock(&placed_lock);
		struct placed_mem *e = placed_slot(*out);
		if (e) {
			e->mem = *out;
			e->size = ai->allocationSize;
			e->placed = NULL;
			e->original = NULL;
		}
		pthread_mutex_unlock(&placed_lock);
	}
	return r;
}

static PFN_vkMapMemory placed_map_fn(VkDevice d)
{
	// The memory cache tracks vkMapMemory. A placed map moves the pages, and the cache
	// would later unmap them at the driver's address. Map through the driver, and keep
	// the cache's mapped flag clear so a free does not unmap the moved range.
	(void)d;
	return (PFN_vkMapMemory)down_gdpa(d, "vkMapMemory");
}

static PFN_vkUnmapMemory placed_unmap_fn(VkDevice d)
{
	return (PFN_vkUnmapMemory)down_gdpa(d, "vkUnmapMemory");
}

// Move a placed mapping back to the address the driver returned, then unmap it there.
// Wine keeps the placed range reserved until after vkUnmapMemory2 returns.
static int placed_restore(VkDevice d, VkDeviceMemory mem)
{
	pthread_mutex_lock(&placed_lock);
	struct placed_mem *e = placed_find(mem);
	void *placed = e ? e->placed : NULL;
	void *original = e ? e->original : NULL;
	VkDeviceSize span = e ? e->span : 0;
	if (e) {
		e->placed = NULL;
		e->original = NULL;
		e->span = 0;
	}
	pthread_mutex_unlock(&placed_lock);
	if (!placed || !original || !span)
		return 0;
	// MREMAP_FIXED replaces the reservation at original. A munmap first would leave a hole
	// another thread's mmap can fill, and the mremap would then overwrite that mapping.
	void *back = mremap(placed, span, span, MREMAP_MAYMOVE | MREMAP_FIXED, original);
	if (back == MAP_FAILED) {
		fprintf(stderr, "quest1_vkshim: placed unmap mremap failed: %s\n", strerror(errno));
		return -1;
	}
	mmap(placed, span, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
	return 1;
}

static VKAPI_ATTR void VKAPI_CALL PlacedFreeMemory(VkDevice d, VkDeviceMemory mem, const VkAllocationCallbacks *alloc)
{
	// vkFreeMemory unmaps implicitly, and the driver unmaps the address it returned.
	if (placed_restore(d, mem) > 0) {
		PFN_vkUnmapMemory unmap = placed_unmap_fn(d);
		if (unmap)
			unmap(d, mem);
	}
	pthread_mutex_lock(&placed_lock);
	struct placed_mem *e = placed_find(mem);
	if (e)
		memset(e, 0, sizeof(*e));
	pthread_mutex_unlock(&placed_lock);
	PFN_vkFreeMemory down = placed_next_free;
	if (!down)
		down = (PFN_vkFreeMemory)down_gdpa(d, "vkFreeMemory");
	down(d, mem, alloc);
}

static void *placed_info_address(const void *pnext)
{
	for (const VkBaseInStructure *s = pnext; s; s = s->pNext)
		if (s->sType == VK_STRUCTURE_TYPE_MEMORY_MAP_PLACED_INFO_EXT)
			return ((const VkMemoryMapPlacedInfoEXT *)s)->pPlacedAddress;
	return NULL;
}

static VKAPI_ATTR VkResult VKAPI_CALL PlacedMapMemory2(VkDevice d, const VkMemoryMapInfoKHR *info, void **data)
{
	PFN_vkMapMemory map = placed_map_fn(d);
	if (!map)
		return VK_ERROR_MEMORY_MAP_FAILED;
	void *want = (info->flags & VK_MEMORY_MAP_PLACED_BIT_EXT) ? placed_info_address(info->pNext) : NULL;
	// Wine maps with vkMapMemory2 also where it places nothing. Until 2026-12-28 that went to the driver alone, the BC part never saw
	// the mapping, and every texture of a PC game went to the GPU as it was (Beat Saber: 745 copies, all garbled).
	if (!want && q1_bc_on())
		return q1_bc_map(d, info->memory, info->offset, info->size, 0, map, data);
	// Wine maps the whole allocation at offset 0 and adds the caller's offset afterwards.
	VkDeviceSize size = info->size;
	pthread_mutex_lock(&placed_lock);
	struct placed_mem *e = placed_find(info->memory);
	VkDeviceSize alloc_size = e ? e->size : 0;
	pthread_mutex_unlock(&placed_lock);
	if (size == VK_WHOLE_SIZE)
		size = alloc_size > info->offset ? alloc_size - info->offset : 0;
	if (!size)
		return VK_ERROR_MEMORY_MAP_FAILED;
	void *ptr = NULL;
	// (our layer is told that it moves: MapMemory in quest1_compat_cmdbuf.c takes the flag off again)
	VkResult r = map(d, info->memory, info->offset, size, want && layer_gdpa ? VK_MEMORY_MAP_PLACED_BIT_EXT : 0, &ptr);
	if (r != VK_SUCCESS || !want) {
		if (r == VK_SUCCESS)
			*data = ptr;
		return r;
	}
	VkDeviceSize span = placed_page_up(size);
	long page = sysconf(_SC_PAGESIZE);
	if (((uintptr_t)ptr | (uintptr_t)want) & (uintptr_t)(page - 1)) {
		fprintf(stderr, "quest1_vkshim: placed map address is not page aligned\n");
		placed_unmap_fn(d)(d, info->memory);
		return VK_ERROR_MEMORY_MAP_FAILED;
	}
	void *moved = mremap(ptr, span, span, MREMAP_MAYMOVE | MREMAP_FIXED, want);
	if (moved == MAP_FAILED) {
		fprintf(stderr, "quest1_vkshim: placed map mremap %llu bytes failed: %s\n",
		        (unsigned long long)span, strerror(errno));
		placed_unmap_fn(d)(d, info->memory);
		return VK_ERROR_MEMORY_MAP_FAILED;
	}
	// Keep the driver's address reserved so the mapping can be moved back before vkUnmapMemory.
	if (mmap(ptr, span, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) {
		fprintf(stderr, "quest1_vkshim: placed map could not reserve the driver address: %s\n", strerror(errno));
		mremap(moved, span, span, MREMAP_MAYMOVE | MREMAP_FIXED, ptr);
		placed_unmap_fn(d)(d, info->memory);
		return VK_ERROR_MEMORY_MAP_FAILED;
	}
	pthread_mutex_lock(&placed_lock);
	e = placed_find(info->memory);
	if (e) {
		e->placed = moved;
		e->original = ptr;
		e->span = span;
	}
	pthread_mutex_unlock(&placed_lock);
	if (!e) {
		fprintf(stderr, "quest1_vkshim: placed map of untracked memory\n");
		mremap(moved, span, span, MREMAP_MAYMOVE | MREMAP_FIXED, ptr);
		placed_unmap_fn(d)(d, info->memory);
		return VK_ERROR_MEMORY_MAP_FAILED;
	}
	if (q1_bc_on())
		q1_bc_mapped(info->memory, (char *)moved - info->offset);
	*data = moved;
	return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL PlacedUnmapMemory2(VkDevice d, const VkMemoryUnmapInfoKHR *info)
{
	int placed = placed_restore(d, info->memory);
	if (placed < 0)
		return VK_ERROR_MEMORY_MAP_FAILED;
	if (q1_bc_on() && placed > 0)
		q1_bc_unmapped(info->memory);
	else if (q1_bc_on() && q1_bc_keeps(info->memory))
		return VK_SUCCESS;
	PFN_vkUnmapMemory unmap = placed_unmap_fn(d);
	if (!unmap)
		return VK_ERROR_MEMORY_MAP_FAILED;
	unmap(d, info->memory);
	return VK_SUCCESS;
}

static PFN_vkVoidFunction placed_proc(const char *name, PFN_vkVoidFunction next)
{
	if (!placed_needed())
		return NULL;
#define P(n, slot, fn)                                                                                                 \
	if (!strcmp(name, n)) {                                                                                        \
		slot = (__typeof__(slot))next;                                                                          \
		return (PFN_vkVoidFunction)fn;                                                                         \
	}
	P("vkEnumerateDeviceExtensionProperties", placed_next_enum, PlacedEnumerateDeviceExtensionProperties)
	P("vkGetPhysicalDeviceFeatures2", placed_next_features, PlacedGetPhysicalDeviceFeatures2)
	P("vkGetPhysicalDeviceFeatures2KHR", placed_next_features, PlacedGetPhysicalDeviceFeatures2)
	P("vkGetPhysicalDeviceProperties2", placed_next_properties, PlacedGetPhysicalDeviceProperties2)
	P("vkGetPhysicalDeviceProperties2KHR", placed_next_properties, PlacedGetPhysicalDeviceProperties2)
	P("vkAllocateMemory", placed_next_alloc, PlacedAllocateMemory)
	P("vkFreeMemory", placed_next_free, PlacedFreeMemory)
#undef P
	if (!strcmp(name, "vkMapMemory2") || !strcmp(name, "vkMapMemory2KHR"))
		return (PFN_vkVoidFunction)PlacedMapMemory2;
	if (!strcmp(name, "vkUnmapMemory2") || !strcmp(name, "vkUnmapMemory2KHR"))
		return (PFN_vkVoidFunction)PlacedUnmapMemory2;
	(void)next;
	return NULL;
}

static int placed_ext_ours(const char *name)
{
	if (placed_driver_has_map2 != 1 && !strcmp(name, VK_KHR_MAP_MEMORY_2_EXTENSION_NAME))
		return 1;
	if (placed_driver_has_placed != 1 && !strcmp(name, VK_EXT_MAP_MEMORY_PLACED_EXTENSION_NAME))
		return 1;
	return 0;
}

// --- one queue for Steam's and SteamVR's browsers (quest1_onequeue.h) ----------------------------------------------------
// A pointer for each name: behind a KHR name, Android's loader has a function that does nothing for an instance without that extension, and
// ANGLE's and vrclient's instances are in one process.
static PFN_vkGetPhysicalDeviceQueueFamilyProperties oq_families;
static PFN_vkGetPhysicalDeviceQueueFamilyProperties2 oq_families2, oq_families2khr;
static PFN_vkGetPhysicalDeviceFeatures2 oq_features2, oq_features2khr;

static VKAPI_ATTR void VKAPI_CALL OqFamilies(VkPhysicalDevice pd, uint32_t *n, VkQueueFamilyProperties *f)
{
	oq_families(pd, n, f);
	for (uint32_t i = 0; f && i < *n; i++)
		onequeue_family(&f[i]);
}

#define OQ_FAMILIES2(name, real)                                                                                       \
	static VKAPI_ATTR void VKAPI_CALL name(VkPhysicalDevice pd, uint32_t *n, VkQueueFamilyProperties2 *f)          \
	{                                                                                                              \
		real(pd, n, f);                                                                                        \
		for (uint32_t i = 0; f && i < *n; i++)                                                                 \
			onequeue_family(&f[i].queueFamilyProperties);                                                  \
	}
#define OQ_FEATURES2(name, real)                                                                                       \
	static VKAPI_ATTR void VKAPI_CALL name(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2 *f)                      \
	{                                                                                                              \
		real(pd, f);                                                                                           \
		onequeue_features(f);                                                                                  \
	}
OQ_FAMILIES2(OqFamilies2, oq_families2)
OQ_FAMILIES2(OqFamilies2KHR, oq_families2khr)
OQ_FEATURES2(OqFeatures2, oq_features2)
OQ_FEATURES2(OqFeatures2KHR, oq_features2khr)

//! These entry points in place of `next`, or `next`.
static PFN_vkVoidFunction onequeue_proc(const char *name, PFN_vkVoidFunction next)
{
	if (!next || !onequeue_wanted(program_invocation_short_name))
		return next;
#define O(n, real, fn)                                                                                                 \
	if (!strcmp(name, n)) {                                                                                        \
		real = (__typeof__(real))next;                                                                          \
		return (PFN_vkVoidFunction)fn;                                                                         \
	}
	O("vkGetPhysicalDeviceQueueFamilyProperties", oq_families, OqFamilies)
	O("vkGetPhysicalDeviceQueueFamilyProperties2", oq_families2, OqFamilies2)
	O("vkGetPhysicalDeviceQueueFamilyProperties2KHR", oq_families2khr, OqFamilies2KHR)
	O("vkGetPhysicalDeviceFeatures2", oq_features2, OqFeatures2)
	O("vkGetPhysicalDeviceFeatures2KHR", oq_features2khr, OqFeatures2KHR)
#undef O
	return next;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateDeviceTrampoline(VkPhysicalDevice pd, const VkDeviceCreateInfo *ci,
                                                             const VkAllocationCallbacks *alloc, VkDevice *out)
{
	// the emulated extensions are not the driver's to enable, nor their feature structure; the others once (quest1_names.h)
	if (emu_enabled())
		emu_query(pd);
	if (placed_enabled())
		placed_query(pd);
	VkDeviceCreateInfo c = *ci;
	const char **names = NULL;
	if (ci->enabledExtensionCount) {
		names = calloc(ci->enabledExtensionCount, sizeof(*names));
		if (!names)
			return VK_ERROR_OUT_OF_HOST_MEMORY;
		c.enabledExtensionCount = 0;
		for (uint32_t i = 0; i < ci->enabledExtensionCount; i++) {
			bool ours = placed_enabled() && placed_ext_ours(ci->ppEnabledExtensionNames[i]);
			for (int k = 0; k < EMU_COUNT; k++)
				ours |= emu_on(k) && !strcmp(ci->ppEnabledExtensionNames[i], emu_ext[k].name);
			if (!ours)
				q1_name_add(names, &c.enabledExtensionCount, ci->ppEnabledExtensionNames[i]);
		}
		c.ppEnabledExtensionNames = names;
	}
	ci = &c;
	struct emu_cut pv = {NULL, NULL};
	struct emu_cut placed = {NULL, NULL};
	if (emu_on(EMU_PROVOKING_VERTEX))
		pv = emu_unlink(ci, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT);
	if (placed_enabled() && placed_driver_has_placed != 1)
		placed = emu_unlink(ci, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT);
	// nor are the BC textures that the stage above gives (quest1_vkshim_bc.c)
	VkBool32 *bc = NULL;
	VkDeviceCreateInfo without;
	VkPhysicalDeviceFeatures feats;
	if (q1_bc_on()) {
		if (ci->pEnabledFeatures) { // a copy: the program's may be a constant
			feats = *ci->pEnabledFeatures;
			feats.textureCompressionBC = VK_FALSE;
			without = *ci;
			without.pEnabledFeatures = &feats;
			ci = &without;
		}
		for (const VkBaseInStructure *p = ci->pNext; p; p = p->pNext)
			if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 &&
			    ((VkPhysicalDeviceFeatures2 *)p)->features.textureCompressionBC)
				bc = &((VkPhysicalDeviceFeatures2 *)p)->features.textureCompressionBC;
	}
	if (bc)
		*bc = VK_FALSE;
	VkInstance in = instance_of(pd);
	VkResult r = CreateDevice(pd, ci, alloc, out, in);
	if (bc)
		*bc = VK_TRUE;
	emu_relink(placed);
	emu_relink(pv);
	free(names);
	if (r == VK_SUCCESS)
		q1_bc_device(pd, *out, down_gipa, in, down_gdpa);
	return r;
}

static VKAPI_ATTR void VKAPI_CALL DestroyInstance(VkInstance instance, const VkAllocationCallbacks *alloc)
{
	if (!instance)
		return;
	PFN_vkDestroyInstance f = (PFN_vkDestroyInstance)down_gipa(instance, "vkDestroyInstance");
	instance_gone(instance);
	if (f)
		f(instance, alloc);
}

// Wrappers already chosen for this name, then the placed-map entry points. MapMemory2 is
// absent from the driver, so the placed hook has to run even when next is NULL.
static PFN_vkVoidFunction shim_proc(const char *name, PFN_vkVoidFunction next)
{
	next = onequeue_proc(name, emu_proc(name, next));
	PFN_vkVoidFunction w = no_mutable_proc(name, next);
	if (w)
		next = w;
	w = mem_cache_proc(name, next);
	if (w)
		next = w;
	w = cached_proc(name, next);
	if (w)
		next = w;
	w = placed_proc(name, next);
	return w ? w : next;
}


EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *name);

EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char *name)
{
	READY();
	if (strcmp(name, "vkGetDeviceProcAddr") == 0)
		return (PFN_vkVoidFunction)vkGetDeviceProcAddr;
	PFN_vkVoidFunction w = wsi_proc(name);
	if (w)
		return q1_bc_proc(name, w);
	return q1_bc_proc(name, shim_proc(name, down_gdpa(device, name)));
}

EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(const char *layer, uint32_t *count,
                                                                             VkExtensionProperties *props)
{
	READY();
	PFN_vkEnumerateInstanceExtensionProperties down = (PFN_vkEnumerateInstanceExtensionProperties)next_gipa(
	    VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties");
	if (layer)
		return down(layer, count, props);
	// append VK_KHR_xcb_surface / VK_KHR_xlib_surface, and hide VK_EXT_debug_utils:
	// the driver lists it and then refuses it at instance creation (2026-12-27).
	uint32_t n = 0;
	VkResult r = down(NULL, &n, NULL);
	if (r != VK_SUCCESS)
		return r;
	VkExtensionProperties *all = calloc(n + wsi_instance_ext_count, sizeof(*all));
	if (!all)
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	r = down(NULL, &n, all);
	if (r < 0) {
		free(all);
		return r;
	}
	{
		uint32_t kept = 0;
		for (uint32_t i = 0; i < n; i++)
			if (strcmp(all[i].extensionName, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) != 0)
				all[kept++] = all[i];
		n = kept;
	}
	for (unsigned k = 0; wsi_enabled() && k < wsi_instance_ext_count; k++) {
		int have = 0;
		for (uint32_t i = 0; i < n; i++)
			have |= strcmp(all[i].extensionName, wsi_instance_exts[k]) == 0;
		if (!have) {
			snprintf(all[n].extensionName, sizeof(all[n].extensionName), "%s", wsi_instance_exts[k]);
			all[n].specVersion = 6;
			n++;
		}
	}
	if (!props) {
		*count = n;
		r = VK_SUCCESS;
	} else {
		uint32_t m = *count < n ? *count : n;
		memcpy(props, all, m * sizeof(*props));
		*count = m;
		r = m < n ? VK_INCOMPLETE : VK_SUCCESS;
	}
	free(all);
	return r;
}

EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(uint32_t *count, VkLayerProperties *props)
{
	*count = 0; // the compat layer is always on and not enumerable
	return VK_SUCCESS;
}

EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceVersion(uint32_t *version)
{
	READY();
	PFN_vkEnumerateInstanceVersion f =
	    (PFN_vkEnumerateInstanceVersion)next_gipa(VK_NULL_HANDLE, "vkEnumerateInstanceVersion");
	if (!f) {
		*version = VK_API_VERSION_1_0;
		return VK_SUCCESS;
	}
	return f(version);
}

EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *name)
{
	READY();
	if (!next_gipa)
		return NULL;
#define G(n, fn)                                                                                                       \
	if (strcmp(name, n) == 0)                                                                                      \
		return (PFN_vkVoidFunction)fn;
	G("vkGetInstanceProcAddr", vkGetInstanceProcAddr)
	G("vkGetDeviceProcAddr", vkGetDeviceProcAddr)
	G("vkCreateInstance", vkCreateInstance)
	G("vkEnumerateInstanceExtensionProperties", vkEnumerateInstanceExtensionProperties)
	G("vkEnumerateInstanceLayerProperties", vkEnumerateInstanceLayerProperties)
	G("vkEnumerateInstanceVersion", vkEnumerateInstanceVersion)
#undef G
	if (!instance)
		return NULL;
	if (strcmp(name, "vkDestroyInstance") == 0)
		return (PFN_vkVoidFunction)DestroyInstance;
	if (strcmp(name, "vkCreateDevice") == 0)
		return (PFN_vkVoidFunction)CreateDeviceTrampoline;
	PFN_vkVoidFunction w = wsi_proc(name);
	if (w)
		return q1_bc_proc(name, w);
	return q1_bc_proc(name, shim_proc(name, down_gipa(instance, name)));
}

#include "quest1_exports.c"
