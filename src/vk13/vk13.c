// VK_LAYER_QUEST1_vulkan13: what a Vulkan 1.1 driver can be given of Vulkan 1.2 and 1.3, for applications.
//
// The Adreno 540's driver stops at 1.1.128 and no other driver supports this GPU (docs/vulkan13.md has the whole table).
// This layer is an ordinary Vulkan layer for the programs one starts it for. It is not SteamVR's
// (src/vklayer-steamvr), which pretends what vrcompositor asks for and does not use; here nothing is reported that is
// not there:
//  - an extension that the driver lacks is listed when this layer really does it (vk13_tables.h, VK13_OURS);
//  - QUEST1_VK13=ext (the default) leaves the version at 1.1; =1.2 or =1.3 changes the version, for a program that looks at
//    nothing else. Every feature still answers the truth, and what that version requires and is missing is written to
//    stderr once (QUEST1_VK13_QUIET=1: not).
//
// synchronization2 is Khronos' own layer (Vulkan-ExtensionLayer, Apache-2.0, built by build.sh, unchanged), which this one
// loads below itself: QUEST1_VK13_BELOW, a colon-separated list of libraries, the first nearest to the application. Unset:
// that one, next to this library. For a program that is SteamVR's client, whose timeline semaphores are shared between
// processes, add SteamVR's layer after it. Under them comes vk13_timeline.c, then the driver.
//
// One translation unit: vk13.c includes the others.
#define _GNU_SOURCE
#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "vk13_spirv.h"
#include "vk13_tables.h"

#define LAYER_NAME "VK_LAYER_QUEST1_vulkan13"
#define EXPORT __attribute__((visibility("default")))
#define MAX_BELOW 4

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
	static int quiet = -1;
	if (quiet < 0) {
		const char *e = getenv("QUEST1_VK13_QUIET");
		quiet = e && *e && strcmp(e, "0") != 0;
	}
	if (quiet)
		return;
	char line[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	fprintf(stderr, "[quest1_vk13] %s\n", line);
}
//! Once per place: a program that does it every frame must not fill the journal.
#define SAY_ONCE(...)                                                                                                  \
	do {                                                                                                           \
		static bool said_;                                                                                     \
		if (!__atomic_exchange_n(&said_, true, __ATOMIC_RELAXED))                                              \
			say(__VA_ARGS__);                                                                              \
	} while (0)

//! The version announced: 11 (QUEST1_VK13=ext), 12 or 13.
static int profile(void)
{
	static int p;
	if (!p) {
		const char *e = getenv("QUEST1_VK13");
		p = e && !strcmp(e, "1.3") ? 13 : e && !strcmp(e, "1.2") ? 12 : 11;
	}
	return p;
}

static const void *find_struct(const void *chain, VkStructureType type)
{
	for (const VkBaseInStructure *s = chain; s; s = s->pNext)
		if (s->sType == type)
			return s;
	return NULL;
}

// --- features: indices of vk13_tables.h -----------------------------------------------------------------------------

enum struct_id
{
#define S(name, type, ver, ext) S_##name,
	VK13_STRUCTS(S)
#undef S
	    S_COUNT
};
enum feature_id
{
#define F(st, field, ver, req) F_##field,
	VK13_FIELDS(F)
#undef F
	    F_COUNT
};

static const struct struct_info
{
	VkStructureType type;
	uint16_t size;
	uint8_t ver;
	const char *ext;
} g_structs[S_COUNT] = {
#define S(name, type, ver, ext)                                                                                        \
	{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_##type##_FEATURES, sizeof(VkPhysicalDevice##name##Features), ver, ext},
    VK13_STRUCTS(S)
#undef S
};
static const struct field_info
{
	const char *name;
	uint16_t st, off, core_off;
	uint8_t ver, req;
} g_fields[F_COUNT] = {
#define F(st, field, ver, req)                                                                                         \
	{#field, S_##st, offsetof(VkPhysicalDevice##st##Features, field),                                              \
	 offsetof(VkPhysicalDeviceVulkan##ver##Features, field), ver, req},
    VK13_FIELDS(F)
#undef F
};
static const struct ext_field
{
	const char *name;
	uint16_t core_off;
	const char *ext;
} g_ext_fields[] = {
#define X(field, ext) {#field, offsetof(VkPhysicalDeviceVulkan12Features, field), ext},
    VK13_EXT_FIELDS(X)
#undef X
};
static const struct promoted
{
	const char *ext;
	int ver;
} g_promoted[] = {
#define P(ext, ver) {ext, ver},
    VK13_PROMOTED(P)
#undef P
};
static const struct ours
{
	const char *ext;
	uint32_t spec;
} g_ours[] = {
#define O(ext, spec) {ext, spec},
    VK13_OURS(O)
#undef O
};
#define COUNT(a) (sizeof(a) / sizeof(*(a)))

#define BOOL_AT(p, off) (*(VkBool32 *)((char *)(p) + (off)))

//! What a physical device can do through this layer, asked once.
struct caps
{
	VkPhysicalDevice pd;
	VkExtensionProperties *below; //!< the driver's extensions, with those of the layers below us
	uint32_t nbelow;
	VkBool32 f[F_COUNT];
	bool ours[COUNT(g_ours)]; //!< this layer gives it (nothing below has it)
	bool sampled_read, sampled_write;
	VkPhysicalDeviceProperties props;
	uint32_t subgroup_size;
	VkDeviceSize max_alloc;
};

static bool below_has(const struct caps *c, const char *ext)
{
	for (uint32_t i = 0; i < c->nbelow; i++)
		if (!strcmp(c->below[i].extensionName, ext))
			return true;
	return false;
}
static int our_index(const char *ext)
{
	for (uint32_t i = 0; i < COUNT(g_ours); i++)
		if (!strcmp(g_ours[i].ext, ext))
			return (int)i;
	return -1;
}
static bool ours(const struct caps *c, const char *ext)
{
	int i = our_index(ext);
	return i >= 0 && c->ours[i];
}

// --- instances and devices -------------------------------------------------------------------------------------------

#define INSTANCE_FUNCS(X)                                                                                              \
	X(DestroyInstance)                                                                                             \
	X(EnumerateDeviceExtensionProperties)                                                                          \
	X(GetPhysicalDeviceProperties)                                                                                 \
	X(GetPhysicalDeviceProperties2)                                                                                \
	X(GetPhysicalDeviceFeatures)                                                                                   \
	X(GetPhysicalDeviceFeatures2)                                                                                  \
	X(GetPhysicalDeviceFormatProperties2)                                                                          \
	X(GetPhysicalDeviceImageFormatProperties2)                                                                     \
	X(GetPhysicalDeviceToolProperties)

#define DEVICE_FUNCS(X)                                                                                                \
	X(DestroyDevice)                                                                                               \
	X(GetDeviceQueue)                                                                                              \
	X(GetDeviceQueue2)                                                                                             \
	X(QueueSubmit)                                                                                                 \
	X(QueueSubmit2)                                                                                                \
	X(CreateImage)                                                                                                 \
	X(DestroyImage)                                                                                                \
	X(CreateImageView)                                                                                             \
	X(DestroyImageView)                                                                                            \
	X(CreateSwapchainKHR)                                                                                          \
	X(DestroySwapchainKHR)                                                                                         \
	X(GetSwapchainImagesKHR)                                                                                       \
	X(CreateBuffer)                                                                                                \
	X(DestroyBuffer)                                                                                               \
	X(GetBufferMemoryRequirements2)                                                                                \
	X(GetImageMemoryRequirements2)                                                                                 \
	X(CreateRenderPass)                                                                                            \
	X(DestroyRenderPass)                                                                                           \
	X(CreateFramebuffer)                                                                                           \
	X(DestroyFramebuffer)                                                                                          \
	X(CreateGraphicsPipelines)                                                                                     \
	X(CreateComputePipelines)                                                                                      \
	X(CreateShaderModule)                                                                                          \
	X(DestroyPipelineLayout)                                                                                       \
	X(CreateCommandPool)                                                                                           \
	X(DestroyCommandPool)                                                                                          \
	X(AllocateCommandBuffers)                                                                                      \
	X(BeginCommandBuffer)                                                                                          \
	X(EndCommandBuffer)                                                                                            \
	X(CreateFence)                                                                                                 \
	X(DestroyFence)                                                                                                \
	X(ResetFences)                                                                                                 \
	X(WaitForFences)                                                                                               \
	X(ResetQueryPool)                                                                                              \
	X(DestroyQueryPool)                                                                                            \
	X(GetQueryPoolResults)                                                                                         \
	X(CmdResetQueryPool)                                                                                           \
	X(CmdBeginRenderPass)                                                                                          \
	X(CmdEndRenderPass)                                                                                            \
	X(CmdBeginRenderPass2)                                                                                         \
	X(CmdBeginRendering)                                                                                           \
	X(CmdEndRendering)                                                                                             \
	X(CmdCopyBuffer)                                                                                               \
	X(CmdCopyImage)                                                                                                \
	X(CmdBlitImage)                                                                                                \
	X(CmdCopyBufferToImage)                                                                                        \
	X(CmdCopyImageToBuffer)                                                                                        \
	X(CmdResolveImage)                                                                                             \
	X(CmdCopyBuffer2)                                                                                              \
	X(CmdCopyImage2)                                                                                               \
	X(CmdBlitImage2)                                                                                               \
	X(CmdCopyBufferToImage2)                                                                                       \
	X(CmdCopyImageToBuffer2)                                                                                       \
	X(CmdResolveImage2)                                                                                            \
	X(GetDeviceBufferMemoryRequirements)                                                                           \
	X(GetDeviceImageMemoryRequirements)                                                                            \
	X(GetDeviceImageSparseMemoryRequirements)

struct below
{
	void *lib;
	PFN_vkGetInstanceProcAddr gipa;
	PFN_vkGetDeviceProcAddr gdpa;
};

struct instance
{
	void *key;
	VkInstance handle;
	PFN_vkGetInstanceProcAddr gipa; //!< the first element below us
	struct caps *caps[8];
#define X(f) PFN_vk##f f;
	INSTANCE_FUNCS(X)
#undef X
};

struct query_reset
{
	VkQueryPool pool;
	uint32_t first, count;
};
struct reset_slot
{
	VkCommandBuffer cb;
	VkFence fence;
	bool used;
};
struct queue
{
	VkQueue handle;
	uint32_t family;
	pthread_mutex_t lock; //!< the application's and our own submissions
	VkCommandPool pool;
	struct reset_slot slots[8];
	uint32_t next_slot;
};

struct node; // vk13_rendering.c
#define NODES 1024

struct device
{
	void *key;
	VkDevice handle;
	struct instance *in;
	const struct caps *caps;
	PFN_vkGetDeviceProcAddr gdpa;
	PFN_vkSetDeviceLoaderData set_loader_data;
	// what is ours on this device: enabled by the application and missing below
	bool copy2, rendering, imageless, query_reset, maintenance4, stencil_usage;
	bool swapchain; //!< VK_KHR_swapchain is on (Khronos' layer gives its functions in any case)
	pthread_mutex_t lock;
	struct node *nodes[NODES];
	struct target **targets; //!< the framebuffers made here
	uint32_t ntargets, ctargets;
	struct pass *passes;
	VkPipelineLayout *layouts; //!< destroyed by the application, kept until the device goes (maintenance4)
	uint32_t nlayouts, clayouts;
	struct queue *queues[16];
	uint32_t nqueues;
	struct query_reset *resets; //!< asked for by the host, not on the GPU yet
	uint32_t nresets, cresets;
#define X(f) PFN_vk##f f;
	DEVICE_FUNCS(X)
#undef X
};

//! Which of our structures a handle belongs to, by its dispatch word (the first one: shared by an instance and its physical
//! devices, by a device, its queues and its command buffers). Read without a lock; an entry is never freed, only used again.
struct entry
{
	struct entry *next;
	void *key, *object;
};
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct entry *g_instances, *g_devices;
static struct below g_below[MAX_BELOW];
static uint32_t g_nbelow;

#define KEY(handle) (*(void **)(handle))

static void *entry_find(struct entry *const *table, void *key)
{
	for (const struct entry *e = __atomic_load_n(table, __ATOMIC_ACQUIRE); e; e = e->next)
		if (__atomic_load_n(&e->key, __ATOMIC_ACQUIRE) == key)
			return e->object;
	return NULL;
}
static bool entry_add(struct entry **table, void *key, void *object)
{
	pthread_mutex_lock(&g_lock);
	struct entry *e = *table;
	while (e && e->key)
		e = e->next;
	if (e) {
		e->object = object;
		__atomic_store_n(&e->key, key, __ATOMIC_RELEASE);
	} else if ((e = malloc(sizeof(*e)))) {
		*e = (struct entry){*table, key, object};
		__atomic_store_n(table, e, __ATOMIC_RELEASE);
	}
	pthread_mutex_unlock(&g_lock);
	return e != NULL;
}
static void entry_remove(struct entry **table, void *key)
{
	pthread_mutex_lock(&g_lock);
	for (struct entry *e = *table; e; e = e->next)
		if (e->key == key)
			__atomic_store_n(&e->key, NULL, __ATOMIC_RELEASE);
	pthread_mutex_unlock(&g_lock);
}
static struct instance *instance_of(const void *h) { return entry_find(&g_instances, KEY(h)); }
static struct device *device_of(const void *h) { return entry_find(&g_devices, KEY(h)); }

//! Whichever of vkX, vkXKHR and vkXEXT is there.
static PFN_vkVoidFunction any_name(PFN_vkVoidFunction (*get)(void *, const char *), void *h, const char *name)
{
	PFN_vkVoidFunction f = get(h, name);
	static const char *const suffix[] = {"KHR", "EXT"};
	for (int i = 0; i < 2 && !f; i++) {
		char n[128];
		snprintf(n, sizeof(n), "%s%s", name, suffix[i]);
		f = get(h, n);
	}
	return f;
}

#include "vk13_timeline.c"

static void load_below(void)
{
	char list[1024];
	const char *e = getenv("QUEST1_VK13_BELOW");
	if (e) {
		snprintf(list, sizeof(list), "%s", e);
	} else {
		Dl_info di;
		char dir[400] = ".";
		if (dladdr((void *)load_below, &di) && di.dli_fname && strrchr(di.dli_fname, '/'))
			snprintf(dir, sizeof(dir), "%.*s", (int)(strrchr(di.dli_fname, '/') - di.dli_fname), di.dli_fname);
		snprintf(list, sizeof(list), "%s/libVkLayer_khronos_synchronization2.so", dir);
	}
	char *save = NULL;
	for (char *p = strtok_r(list, ":", &save); p; p = strtok_r(NULL, ":", &save)) {
		if (g_nbelow == MAX_BELOW)
			break;
		void *lib = dlopen(p, RTLD_NOW | RTLD_LOCAL);
		PFN_vkNegotiateLoaderLayerInterfaceVersion neg =
		    lib ? (PFN_vkNegotiateLoaderLayerInterfaceVersion)dlsym(lib, "vkNegotiateLoaderLayerInterfaceVersion") : NULL;
		VkNegotiateLayerInterface ni = {LAYER_NEGOTIATE_INTERFACE_STRUCT, NULL, 2, NULL, NULL, NULL};
		if (lib && !neg) { // the loader's first interface: the two functions by their names
			ni.pfnGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
			ni.pfnGetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)dlsym(lib, "vkGetDeviceProcAddr");
		}
		if (!lib || (neg && neg(&ni) != VK_SUCCESS) || !ni.pfnGetInstanceProcAddr || !ni.pfnGetDeviceProcAddr) {
			say("%s: not loaded (%s), what it gives will be missing", p, lib ? "not a layer" : dlerror());
			continue;
		}
		g_below[g_nbelow++] = (struct below){lib, ni.pfnGetInstanceProcAddr, ni.pfnGetDeviceProcAddr};
	}
}

#include "vk13_physdev.c"
#include "vk13_rendering.c"
#include "vk13_commands.c"

// --- vkCreateInstance and vkCreateDevice --------------------------------------------------------------------------------

static PFN_vkVoidFunction get_inst(void *h, const char *n) { return ((struct instance *)h)->gipa(((struct instance *)h)->handle, n); }
static PFN_vkVoidFunction get_dev(void *h, const char *n) { return ((struct device *)h)->gdpa(((struct device *)h)->handle, n); }

static VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *alloc,
                                                     VkInstance *out)
{
	static pthread_once_t once = PTHREAD_ONCE_INIT;
	pthread_once(&once, load_below);

	VkLayerInstanceCreateInfo *link = (VkLayerInstanceCreateInfo *)ci->pNext;
	while (link && !(link->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && link->function == VK_LAYER_LINK_INFO))
		link = (VkLayerInstanceCreateInfo *)link->pNext;
	if (!link || !link->u.pLayerInfo)
		return VK_ERROR_INITIALIZATION_FAILED;
	VkLayerInstanceLink *real = link->u.pLayerInfo;
	g_real_gipa = real->pfnNextGetInstanceProcAddr;

	// our own small chain: this layer, those of g_below, then what the loader put under us
	VkLayerInstanceLink links[MAX_BELOW];
	for (uint32_t i = 0; i < g_nbelow; i++) {
		links[i] = *real;
		links[i].pNext = i + 1 < g_nbelow ? &links[i + 1] : real->pNext;
		links[i].pfnNextGetInstanceProcAddr = i + 1 < g_nbelow ? g_below[i + 1].gipa : tail_gipa;
	}
	PFN_vkGetInstanceProcAddr next = g_nbelow ? g_below[0].gipa : tail_gipa;
	link->u.pLayerInfo = g_nbelow ? &links[0] : real->pNext;

	// the driver and the layers below are told of the version they know
	VkInstanceCreateInfo c = *ci;
	VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
	if (ci->pApplicationInfo)
		app = *ci->pApplicationInfo;
	if (VK_API_VERSION_MINOR(app.apiVersion) != 1)
		app.apiVersion = VK_API_VERSION_1_1;
	c.pApplicationInfo = &app;
	PFN_vkCreateInstance create = (PFN_vkCreateInstance)next(VK_NULL_HANDLE, "vkCreateInstance");
	VkResult r = create ? create(&c, alloc, out) : VK_ERROR_INITIALIZATION_FAILED;
	if (r != VK_SUCCESS)
		return r;
	struct instance *in = calloc(1, sizeof(*in));
	if (!in)
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	in->key = KEY(*out);
	in->handle = *out;
	in->gipa = next;
#define X(f) in->f = (PFN_vk##f)any_name(get_inst, in, "vk" #f);
	INSTANCE_FUNCS(X)
#undef X
	// Khronos' layer knows the physical devices it has seen enumerated, and crashes on another: a program may take its own from
	// vkEnumeratePhysicalDeviceGroups (the conformance tests do, 2026-12-24)
	PFN_vkEnumeratePhysicalDevices devices = (PFN_vkEnumeratePhysicalDevices)next(*out, "vkEnumeratePhysicalDevices");
	VkPhysicalDevice pds[16];
	uint32_t npds = COUNT(pds);
	if (devices)
		devices(*out, &npds, pds);
	if (!entry_add(&g_instances, in->key, in)) {
		in->DestroyInstance(*out, alloc);
		free(in);
		return VK_ERROR_OUT_OF_HOST_MEMORY;
	}
	return VK_SUCCESS;
}

static VKAPI_ATTR void VKAPI_CALL DestroyInstance(VkInstance h, const VkAllocationCallbacks *alloc)
{
	struct instance *in = h ? instance_of(h) : NULL;
	if (!in)
		return;
	entry_remove(&g_instances, in->key);
	in->DestroyInstance(h, alloc);
	for (uint32_t i = 0; i < COUNT(in->caps); i++)
		if (in->caps[i]) {
			free(in->caps[i]->below);
			free(in->caps[i]);
		}
	free(in);
}

//! The size of the structures an application chains to VkDeviceCreateInfo, 0 when unknown.
static size_t device_struct_size(VkStructureType t)
{
	for (uint32_t i = 0; i < S_COUNT; i++)
		if (g_structs[i].type == t)
			return g_structs[i].size;
	switch ((int)t) {
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2: return sizeof(VkPhysicalDeviceFeatures2);
	case VK_STRUCTURE_TYPE_DEVICE_GROUP_DEVICE_CREATE_INFO: return sizeof(VkDeviceGroupDeviceCreateInfo);
	case VK_STRUCTURE_TYPE_DEVICE_PRIVATE_DATA_CREATE_INFO: return sizeof(VkDevicePrivateDataCreateInfo);
	case VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO: return sizeof(VkLayerDeviceCreateInfo);
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES_EXT:
		return sizeof(VkPhysicalDeviceIndexTypeUint8FeaturesEXT);
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_LINE_RASTERIZATION_FEATURES_EXT:
		return sizeof(VkPhysicalDeviceLineRasterizationFeaturesEXT);
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_DENSITY_MAP_FEATURES_EXT:
		return sizeof(VkPhysicalDeviceFragmentDensityMapFeaturesEXT);
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_DENSITY_MAP_2_FEATURES_EXT:
		return sizeof(VkPhysicalDeviceFragmentDensityMap2FeaturesEXT);
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT:
		return sizeof(VkPhysicalDeviceExtendedDynamicStateFeaturesEXT);
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_2_FEATURES_EXT:
		return sizeof(VkPhysicalDeviceExtendedDynamicState2FeaturesEXT);
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT:
		return sizeof(VkPhysicalDeviceCustomBorderColorFeaturesEXT);
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TEXEL_BUFFER_ALIGNMENT_FEATURES_EXT:
		return sizeof(VkPhysicalDeviceTexelBufferAlignmentFeaturesEXT);
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT:
		return sizeof(VkPhysicalDeviceRobustness2FeaturesEXT);
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT:
		return sizeof(VkPhysicalDeviceTransformFeedbackFeaturesEXT);
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_EXT:
		return sizeof(VkPhysicalDeviceVertexAttributeDivisorFeaturesEXT);
	default: return 0;
	}
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo *ci,
                                                   const VkAllocationCallbacks *alloc, VkDevice *out)
{
	struct instance *in = instance_of(pd);
	const struct caps *c = in ? caps_of(in, pd) : NULL;
	if (!c)
		return VK_ERROR_INITIALIZATION_FAILED;

	// 1. what the application asks for, from the three core structures and the single ones
	VkBool32 want[F_COUNT] = {0};
	const char *refused = NULL;
	for (const VkBaseInStructure *s = ci->pNext; s; s = s->pNext) {
		int ver = s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES   ? 11
		          : s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES ? 12
		          : s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES ? 13
		                                                                              : 0;
		for (uint32_t i = 0; i < F_COUNT; i++)
			if (ver ? g_fields[i].ver == ver : g_structs[g_fields[i].st].type == s->sType)
				want[i] |= BOOL_AT(s, ver ? g_fields[i].core_off : g_fields[i].off);
		if (ver == 12) {
			const VkPhysicalDeviceVulkan12Features *v = (const void *)s;
			for (uint32_t i = 0; i < COUNT(g_ext_fields); i++)
				if (BOOL_AT(s, g_ext_fields[i].core_off) && !below_has(c, g_ext_fields[i].ext))
					refused = g_ext_fields[i].name;
			if (v->subgroupBroadcastDynamicId)
				refused = "subgroupBroadcastDynamicId";
			if (v->descriptorIndexing && !descriptor_indexing(c))
				refused = "descriptorIndexing";
		}
	}
	for (uint32_t i = 0; i < F_COUNT; i++)
		if (want[i] && !c->f[i])
			refused = g_fields[i].name;
	if (refused) {
		say("vkCreateDevice: %s was asked for and is not there", refused);
		return VK_ERROR_FEATURE_NOT_PRESENT;
	}

	// 2. the extensions: ours are not passed down, and those of the announced version are enabled where they exist
	uint32_t n = 0;
	const char **names = calloc(ci->enabledExtensionCount + COUNT(g_promoted) + 1, sizeof(*names));
	char *mem = calloc(1, 16384);
	struct device *d = calloc(1, sizeof(*d));
	VkResult r = VK_ERROR_OUT_OF_HOST_MEMORY;
	if (!names || !mem || !d)
		goto fail;
	bool asked[COUNT(g_ours)] = {false};
	for (uint32_t i = 0; i < ci->enabledExtensionCount; i++) {
		int o = our_index(ci->ppEnabledExtensionNames[i]);
		if (o >= 0 && c->ours[o])
			asked[o] = true;
		else if (below_has(c, ci->ppEnabledExtensionNames[i]))
			names[n++] = ci->ppEnabledExtensionNames[i];
		else { // (tail_CreateDevice would drop it without a word)
			say("vkCreateDevice: %s was asked for and is not there", ci->ppEnabledExtensionNames[i]);
			r = VK_ERROR_EXTENSION_NOT_PRESENT;
			goto fail;
		}
	}
	for (uint32_t i = 0; i < COUNT(g_promoted) && profile() > 11; i++) {
		if (g_promoted[i].ver > profile())
			continue;
		int o = our_index(g_promoted[i].ext);
		if (o >= 0 && c->ours[o])
			asked[o] = true;
		bool have = !below_has(c, g_promoted[i].ext);
		for (uint32_t k = 0; k < n && !have; k++)
			have = !strcmp(names[k], g_promoted[i].ext);
		if (!have)
			names[n++] = g_promoted[i].ext;
	}

	// Khronos' layer gives its functions with the feature only, and the extension alone promises them
	for (uint32_t k = 0; k < n; k++) {
		if (!strcmp(names[k], "VK_KHR_synchronization2"))
			want[F_synchronization2] = c->f[F_synchronization2];
		d->swapchain |= !strcmp(names[k], "VK_KHR_swapchain");
	}

	// 3. the chain: copies, without the core structures and ours, then one single structure per group in use
	size_t used = 0;
	VkDeviceCreateInfo nci = *ci;
	VkBaseOutStructure *tail = (VkBaseOutStructure *)&nci;
	VkLayerDeviceCreateInfo *link = NULL;
	for (const VkBaseInStructure *s = ci->pNext; s; s = s->pNext) {
		if (s->sType >= VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES &&
		    s->sType <= VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES)
			continue;
		if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES)
			continue;
		bool ours_or_split = false;
		for (uint32_t i = 0; i < S_COUNT; i++)
			ours_or_split |= g_structs[i].type == s->sType;
		if (ours_or_split)
			continue; // rebuilt below
		size_t size = device_struct_size(s->sType);
		if (!size || used + size > 8192) {
			tail->pNext = (VkBaseOutStructure *)s; // unknown: it and what follows as they are
			for (const VkBaseInStructure *t = s; t; t = t->pNext)
				if (t->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO &&
				    ((const VkLayerDeviceCreateInfo *)t)->function == VK_LAYER_LINK_INFO)
					link = (VkLayerDeviceCreateInfo *)t;
			tail = NULL;
			break;
		}
		VkBaseOutStructure *copy = memcpy(mem + used, s, size);
		used += (size + 15) & ~(size_t)15;
		copy->pNext = NULL;
		tail->pNext = copy;
		tail = copy;
		if (s->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO) {
			VkLayerDeviceCreateInfo *l = (VkLayerDeviceCreateInfo *)copy;
			if (l->function == VK_LAYER_LINK_INFO)
				link = l;
			else if (l->function == VK_LOADER_DATA_CALLBACK)
				d->set_loader_data = l->u.pfnSetDeviceLoaderData;
		}
	}
	if (!link || !link->u.pLayerInfo) {
		r = VK_ERROR_INITIALIZATION_FAILED;
		goto fail;
	}
	const void *rest = tail ? NULL : nci.pNext;
	for (uint32_t st = 0; st < S_COUNT; st++) {
		bool on = false;
		for (uint32_t i = 0; i < F_COUNT; i++)
			on |= g_fields[i].st == st && want[i];
		bool is_ours = g_structs[st].ver > 11 && !below_has(c, g_structs[st].ext);
		if (!on || is_ours || used + g_structs[st].size > 16384)
			continue;
		VkBaseOutStructure *s = (VkBaseOutStructure *)(mem + used);
		used += (g_structs[st].size + 15u) & ~15u;
		s->sType = g_structs[st].type;
		for (uint32_t i = 0; i < F_COUNT; i++)
			if (g_fields[i].st == st)
				BOOL_AT(s, g_fields[i].off) = want[i];
		if (tail) {
			tail->pNext = s;
			tail = s;
		} else { // a chain that ends with the application's own memory: in front of it
			s->pNext = (VkBaseOutStructure *)rest;
			rest = nci.pNext = s;
		}
	}
	nci.enabledExtensionCount = n;
	nci.ppEnabledExtensionNames = names;

	VkLayerDeviceLink *real = link->u.pLayerInfo, links[MAX_BELOW];
	g_real_gdpa = real->pfnNextGetDeviceProcAddr;
	for (uint32_t i = 0; i < g_nbelow; i++) {
		links[i].pNext = i + 1 < g_nbelow ? &links[i + 1] : real->pNext;
		links[i].pfnNextGetInstanceProcAddr = i + 1 < g_nbelow ? g_below[i + 1].gipa : tail_gipa;
		links[i].pfnNextGetDeviceProcAddr = i + 1 < g_nbelow ? g_below[i + 1].gdpa : tail_gdpa;
	}
	link->u.pLayerInfo = g_nbelow ? &links[0] : real->pNext;
	PFN_vkCreateDevice create = (PFN_vkCreateDevice)in->gipa(in->handle, "vkCreateDevice");
	r = create ? create(pd, &nci, alloc, out) : VK_ERROR_INITIALIZATION_FAILED;
	link->u.pLayerInfo = real; // (a copy of the loader's, or the loader's own)
	if (r != VK_SUCCESS)
		goto fail;

	d->key = KEY(*out);
	d->handle = *out;
	d->in = in;
	d->caps = c;
	d->gdpa = g_nbelow ? g_below[0].gdpa : tail_gdpa;
	pthread_mutex_init(&d->lock, NULL);
#define X(f) d->f = (PFN_vk##f)any_name(get_dev, d, "vk" #f);
	DEVICE_FUNCS(X)
#undef X
	// by the extension, not by its feature: its functions have to be there without it too
#define ASKED(e) asked[our_index(e)]
	d->copy2 = ASKED("VK_KHR_copy_commands2");
	d->rendering = ASKED("VK_KHR_dynamic_rendering");
	d->imageless = ASKED("VK_KHR_imageless_framebuffer");
	d->query_reset = ASKED("VK_EXT_host_query_reset");
	d->maintenance4 = ASKED("VK_KHR_maintenance4");
	d->stencil_usage = ASKED("VK_EXT_separate_stencil_usage");
#undef ASKED
	if (!entry_add(&g_devices, d->key, d)) {
		d->DestroyDevice(*out, alloc);
		r = VK_ERROR_OUT_OF_HOST_MEMORY;
		goto fail;
	}
	free(names);
	free(mem);
	return VK_SUCCESS;
fail:
	free(names);
	free(mem);
	free(d);
	return r;
}

static VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice h, const VkAllocationCallbacks *alloc)
{
	struct device *d = h ? device_of(h) : NULL;
	if (!d)
		return;
	rendering_done(d);
	commands_done(d);
	entry_remove(&g_devices, d->key);
	d->DestroyDevice(h, alloc);
	pthread_mutex_destroy(&d->lock);
	free(d);
}

// --- entry points --------------------------------------------------------------------------------------------------------

#define H(f) {"vk" #f, (PFN_vkVoidFunction)f}
static const struct hook
{
	const char *name;
	PFN_vkVoidFunction fn;
} g_instance_hooks[] = {
    H(CreateInstance),
    H(DestroyInstance),
    H(CreateDevice),
    H(EnumerateDeviceExtensionProperties),
    H(GetPhysicalDeviceProperties),
    H(GetPhysicalDeviceProperties2),
    H(GetPhysicalDeviceFeatures2),
    H(GetPhysicalDeviceFormatProperties2),
    H(GetPhysicalDeviceImageFormatProperties2),
    H(GetPhysicalDeviceToolProperties),
};
#undef H

//! ON: the condition under which the hook stands in the application's way; otherwise it gets the next one directly.
#define DEVICE_HOOKS(H)                                                                                                \
	H(DestroyDevice, true)                                                                                         \
	H(CreateShaderModule, true)                                                                                    \
	H(CreateComputePipelines, true)                                                                                \
	H(CreateGraphicsPipelines, true)                                                                               \
	H(CreateImage, d->rendering || d->stencil_usage)                                                               \
	H(DestroyImage, d->rendering)                                                                                  \
	H(CreateImageView, d->rendering)                                                                               \
	H(DestroyImageView, d->rendering || d->imageless)                                                              \
	H(CreateSwapchainKHR, d->rendering)                                                                            \
	H(DestroySwapchainKHR, d->rendering)                                                                           \
	H(GetSwapchainImagesKHR, d->rendering)                                                                         \
	H(BeginCommandBuffer, d->rendering || d->imageless)                                                            \
	H(CmdBeginRendering, d->rendering)                                                                             \
	H(CmdEndRendering, d->rendering)                                                                               \
	H(CreateFramebuffer, d->imageless)                                                                             \
	H(DestroyFramebuffer, d->imageless)                                                                            \
	H(DestroyRenderPass, d->imageless)                                                                             \
	H(CmdBeginRenderPass, d->imageless)                                                                            \
	H(CmdBeginRenderPass2, d->imageless)                                                                           \
	H(GetDeviceQueue, d->query_reset)                                                                              \
	H(GetDeviceQueue2, d->query_reset)                                                                             \
	H(QueueSubmit, d->query_reset)                                                                                 \
	H(QueueSubmit2, d->query_reset)                                                                                \
	H(ResetQueryPool, d->query_reset)                                                                              \
	H(DestroyQueryPool, d->query_reset)                                                                            \
	H(GetQueryPoolResults, d->query_reset)                                                                         \
	H(CmdCopyBuffer2, d->copy2)                                                                                    \
	H(CmdCopyImage2, d->copy2)                                                                                     \
	H(CmdBlitImage2, d->copy2)                                                                                     \
	H(CmdCopyBufferToImage2, d->copy2)                                                                             \
	H(CmdCopyImageToBuffer2, d->copy2)                                                                             \
	H(CmdResolveImage2, d->copy2)                                                                                  \
	H(GetDeviceBufferMemoryRequirements, d->maintenance4)                                                          \
	H(GetDeviceImageMemoryRequirements, d->maintenance4)                                                           \
	H(GetDeviceImageSparseMemoryRequirements, d->maintenance4)                                                     \
	H(DestroyPipelineLayout, d->maintenance4)

//! `name` is "vk" #f, or that with KHR or EXT for the hooks of an extension.
static bool is_name(const char *name, const char *hook)
{
	size_t n = strlen(hook);
	return !strncmp(name, hook, n) && (!name[n] || !strcmp(name + n, "KHR") || !strcmp(name + n, "EXT"));
}

static bool g_known_core(const char *name);

//! The functions of VK_EXT_extended_dynamic_state.
static bool is_dynamic_state(const char *name)
{
	static const char *const names[] = {
	    "vkCmdSetCullMode", "vkCmdSetFrontFace", "vkCmdSetPrimitiveTopology", "vkCmdSetViewportWithCount",
	    "vkCmdSetScissorWithCount", "vkCmdBindVertexBuffers2", "vkCmdSetDepthTestEnable", "vkCmdSetDepthWriteEnable",
	    "vkCmdSetDepthCompareOp", "vkCmdSetDepthBoundsTestEnable", "vkCmdSetStencilTestEnable", "vkCmdSetStencilOp"};
	for (uint32_t i = 0; i < COUNT(names); i++)
		if (is_name(name, names[i]))
			return true;
	return false;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice h, const char *name)
{
	if (!strcmp(name, "vkGetDeviceProcAddr"))
		return (PFN_vkVoidFunction)GetDeviceProcAddr;
	struct device *d = device_of(h);
	if (!d)
		return NULL;
	if ((strstr(name, "Swapchain") && !d->swapchain) || (is_name(name, "vkQueueSubmit2") && !d->QueueSubmit2))
		return NULL; // hooked, but its extension is not on
#define HOOK(f, on)                                                                                                    \
	if ((on) && is_name(name, "vk" #f))                                                                            \
		return (PFN_vkVoidFunction)f;
	DEVICE_HOOKS(HOOK)
#undef HOOK
	if (is_dynamic_state(name) && !below_has(d->caps, "VK_EXT_extended_dynamic_state"))
		return NULL; // the driver has them, and they do nothing (vk13_physdev.c, drop_pretended)
	PFN_vkVoidFunction f = d->gdpa(h, name);
	// the names without a suffix are the announced version's
	if (!f && profile() > 11 && g_known_core(name))
		f = any_name(get_dev, d, name);
	return f;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance h, const char *name)
{
	if (!strcmp(name, "vkGetInstanceProcAddr"))
		return (PFN_vkVoidFunction)GetInstanceProcAddr;
	if (!strcmp(name, "vkGetDeviceProcAddr"))
		return (PFN_vkVoidFunction)GetDeviceProcAddr;
	for (uint32_t i = 0; i < COUNT(g_instance_hooks); i++)
		if (is_name(name, g_instance_hooks[i].name))
			return g_instance_hooks[i].fn;
	if (!h)
		return NULL;
	struct instance *in = instance_of(h);
	if (!in)
		return NULL;
#define HOOK(f, on)                                                                                                    \
	if (is_name(name, "vk" #f))                                                                                    \
		return (PFN_vkVoidFunction)f;
	DEVICE_HOOKS(HOOK) // (each passes on what is not its own)
#undef HOOK
	PFN_vkVoidFunction f = in->gipa(h, name);
	if (!f && profile() > 11 && g_known_core(name))
		f = any_name(get_inst, in, name);
	return f;
}

//! The names the versions 1.2 and 1.3 brought. A program that asks for another one that nobody has gets NULL.
static bool g_known_core(const char *name)
{
	static const char *const known[] = {
	    "vkCmdDrawIndirectCount", "vkCmdDrawIndexedIndirectCount", "vkCreateRenderPass2", "vkCmdBeginRenderPass2",
	    "vkCmdNextSubpass2", "vkCmdEndRenderPass2", "vkResetQueryPool", "vkGetSemaphoreCounterValue", "vkWaitSemaphores",
	    "vkSignalSemaphore", "vkGetBufferDeviceAddress", "vkGetBufferOpaqueCaptureAddress",
	    "vkGetDeviceMemoryOpaqueCaptureAddress", "vkGetPhysicalDeviceToolProperties", "vkCreatePrivateDataSlot",
	    "vkDestroyPrivateDataSlot", "vkSetPrivateData", "vkGetPrivateData", "vkCmdSetEvent2", "vkCmdResetEvent2",
	    "vkCmdWaitEvents2", "vkCmdPipelineBarrier2", "vkCmdWriteTimestamp2", "vkQueueSubmit2", "vkCmdCopyBuffer2",
	    "vkCmdCopyImage2", "vkCmdCopyBufferToImage2", "vkCmdCopyImageToBuffer2", "vkCmdBlitImage2", "vkCmdResolveImage2",
	    "vkCmdBeginRendering", "vkCmdEndRendering", "vkCmdSetCullMode", "vkCmdSetFrontFace", "vkCmdSetPrimitiveTopology",
	    "vkCmdSetViewportWithCount", "vkCmdSetScissorWithCount", "vkCmdBindVertexBuffers2", "vkCmdSetDepthTestEnable",
	    "vkCmdSetDepthWriteEnable", "vkCmdSetDepthCompareOp", "vkCmdSetDepthBoundsTestEnable",
	    "vkCmdSetStencilTestEnable", "vkCmdSetStencilOp", "vkCmdSetRasterizerDiscardEnable", "vkCmdSetDepthBiasEnable",
	    "vkCmdSetPrimitiveRestartEnable", "vkGetDeviceBufferMemoryRequirements", "vkGetDeviceImageMemoryRequirements",
	    "vkGetDeviceImageSparseMemoryRequirements"};
	for (uint32_t i = 0; i < COUNT(known); i++)
		if (!strcmp(known[i], name))
			return true;
	return false;
}

EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *v)
{
	if (v->loaderLayerInterfaceVersion < 2)
		return VK_ERROR_INITIALIZATION_FAILED;
	v->loaderLayerInterfaceVersion = 2;
	v->pfnGetInstanceProcAddr = GetInstanceProcAddr;
	v->pfnGetDeviceProcAddr = GetDeviceProcAddr;
	v->pfnGetPhysicalDeviceProcAddr = NULL;
	return VK_SUCCESS;
}
