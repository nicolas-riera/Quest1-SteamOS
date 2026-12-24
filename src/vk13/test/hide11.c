// VK_LAYER_QUEST1_hide11: makes a PC's Vulkan driver look like the Adreno 540's, to test the vulkan13 layer on it.
//
// For tests only, never installed. Put under the layer being tested (tests/test_vk13.py, run-cts.sh): the version is 1.1, only the
// extensions of recon/vulkaninfo_hybris.txt are there, the functions and structures of later versions are not, and two habits
// of the headset's stack are imitated: a wait of UINT64_MAX gives up at once, vkCreateDevice is not found without an
// instance. Whatever the driver of the headset could not take makes the program end with "hide11: LEAK": a Mesa driver would have
// accepted it and the test would have proved nothing.
#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT(a) (sizeof(a) / sizeof(*(a)))
#define LEAK(...)                                                                                                      \
	do {                                                                                                           \
		fprintf(stderr, "hide11: LEAK: " __VA_ARGS__);                                                         \
		fprintf(stderr, "\n");                                                                                 \
		abort();                                                                                               \
	} while (0)

static const char *const kept[] = {
    "VK_EXT_global_priority", "VK_EXT_index_type_uint8", "VK_EXT_line_rasterization", "VK_EXT_pipeline_creation_cache_control",
    "VK_EXT_pipeline_creation_feedback", "VK_EXT_private_data", "VK_EXT_queue_family_foreign", "VK_EXT_sampler_filter_minmax",
    "VK_EXT_texture_compression_astc_hdr", "VK_KHR_bind_memory2", "VK_KHR_create_renderpass2", "VK_KHR_dedicated_allocation",
    "VK_KHR_descriptor_update_template", "VK_KHR_device_group", "VK_KHR_driver_properties", "VK_KHR_external_fence",
    "VK_KHR_external_fence_fd", "VK_KHR_external_memory", "VK_KHR_external_memory_fd", "VK_KHR_external_semaphore",
    "VK_KHR_external_semaphore_fd", "VK_KHR_get_memory_requirements2", "VK_KHR_incremental_present", "VK_KHR_maintenance1",
    "VK_KHR_maintenance2", "VK_KHR_maintenance3", "VK_KHR_multiview", "VK_KHR_push_descriptor", "VK_KHR_relaxed_block_layout",
    "VK_KHR_sampler_mirror_clamp_to_edge", "VK_KHR_sampler_ycbcr_conversion", "VK_KHR_separate_depth_stencil_layouts",
    "VK_KHR_shader_draw_parameters", "VK_KHR_storage_buffer_storage_class", "VK_KHR_swapchain", "VK_KHR_variable_pointers"};

// structures the driver knows; the others are skipped, as a driver does, or stop the program where they matter
static bool known(VkStructureType t)
{
	if (t < 1000000000 && t > VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO)
		return false; // Vulkan 1.2's three core structures and what may follow
	switch ((int)t) {
	case VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO:
	case VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIVATE_DATA_FEATURES:
	case VK_STRUCTURE_TYPE_DEVICE_PRIVATE_DATA_CREATE_INFO:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_CREATION_CACHE_CONTROL_FEATURES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TEXTURE_COMPRESSION_ASTC_HDR_FEATURES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES_EXT:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_LINE_RASTERIZATION_FEATURES_EXT:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_LINE_RASTERIZATION_PROPERTIES_EXT:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PUSH_DESCRIPTOR_PROPERTIES_KHR:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_FILTER_MINMAX_PROPERTIES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2:
	case VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO: return true;
	default: break;
	}
	// Vulkan 1.1's own came with extensions number 54 to 169 (VK_KHR_multiview to VK_KHR_maintenance3)
	switch ((int)t) {
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_PROPERTIES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VARIABLE_POINTERS_FEATURES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_PROPERTIES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_POINT_CLIPPING_PROPERTIES:
	case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES:
	case VK_STRUCTURE_TYPE_DEVICE_GROUP_DEVICE_CREATE_INFO: return true;
	default: return t <= VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO;
	}
}

// functions that came later; with the extensions kept, some exist under their old name
static bool hidden_function(const char *name)
{
	static const char *const later[] = {
	    "vkCmdDrawIndirectCount", "vkCmdDrawIndexedIndirectCount", "vkResetQueryPool", "vkGetSemaphoreCounterValue",
	    "vkWaitSemaphores", "vkSignalSemaphore", "vkGetBufferDeviceAddress", "vkGetBufferOpaqueCaptureAddress",
	    "vkGetDeviceMemoryOpaqueCaptureAddress", "vkGetPhysicalDeviceToolProperties", "vkCmdSetEvent2", "vkCmdResetEvent2",
	    "vkCmdWaitEvents2", "vkCmdPipelineBarrier2", "vkCmdWriteTimestamp2", "vkQueueSubmit2", "vkCmdCopyBuffer2",
	    "vkCmdCopyImage2", "vkCmdCopyBufferToImage2", "vkCmdCopyImageToBuffer2", "vkCmdBlitImage2", "vkCmdResolveImage2",
	    "vkCmdBeginRendering", "vkCmdEndRendering", "vkCmdSetCullMode", "vkCmdSetFrontFace", "vkCmdSetPrimitiveTopology",
	    "vkCmdSetViewportWithCount", "vkCmdSetScissorWithCount", "vkCmdBindVertexBuffers2", "vkCmdSetDepthTestEnable",
	    "vkCmdSetDepthWriteEnable", "vkCmdSetDepthCompareOp", "vkCmdSetDepthBoundsTestEnable", "vkCmdSetStencilTestEnable",
	    "vkCmdSetStencilOp", "vkCmdSetRasterizerDiscardEnable", "vkCmdSetDepthBiasEnable", "vkCmdSetPrimitiveRestartEnable",
	    "vkGetDeviceBufferMemoryRequirements", "vkGetDeviceImageMemoryRequirements",
	    "vkGetDeviceImageSparseMemoryRequirements"};
	static const char *const renamed[] = {"vkCreateRenderPass2", "vkCmdBeginRenderPass2", "vkCmdNextSubpass2",
	                                      "vkCmdEndRenderPass2", "vkCreatePrivateDataSlot", "vkDestroyPrivateDataSlot",
	                                      "vkSetPrivateData", "vkGetPrivateData"};
	for (unsigned i = 0; i < COUNT(renamed); i++)
		if (!strcmp(name, renamed[i]))
			return true;
	for (unsigned i = 0; i < COUNT(later); i++) {
		size_t n = strlen(later[i]);
		if (!strncmp(name, later[i], n) && (!name[n] || !strcmp(name + n, "KHR") || !strcmp(name + n, "EXT")))
			return true;
	}
	return false;
}

static VkInstance g_instance;
static PFN_vkGetInstanceProcAddr g_gipa;
static PFN_vkGetDeviceProcAddr g_gdpa;
// looked up once: a program makes and destroys several instances, and the functions are the same for all
#define NEXT(f)                                                                                                        \
	({                                                                                                             \
		static PFN_vk##f fn_;                                                                                  \
		if (!fn_)                                                                                              \
			fn_ = (PFN_vk##f)g_gipa(g_instance, "vk" #f);                                                  \
		fn_;                                                                                                   \
	})
static VkDevice g_device; // the last one: tests make them one after the other, and one driver answers for all
#define NEXT_DEV(f)                                                                                                    \
	({                                                                                                             \
		static PFN_vk##f fn_;                                                                                  \
		if (!fn_)                                                                                              \
			fn_ = (PFN_vk##f)g_gdpa(g_device, "vk" #f);                                                    \
		fn_;                                                                                                   \
	})

//! The chain without what the driver does not know, for a call; put back after it.
struct cut
{
	VkBaseOutStructure *at, *was;
};
static unsigned cut_chain(void *head, struct cut *cuts, unsigned max)
{
	unsigned n = 0;
	for (VkBaseOutStructure *s = head; s; s = s->pNext) {
		VkBaseOutStructure *next = s->pNext;
		while (next && !known(next->sType))
			next = next->pNext;
		if (next != s->pNext && n < max) {
			cuts[n++] = (struct cut){s, s->pNext};
			s->pNext = next;
		}
	}
	return n;
}
static void uncut(struct cut *cuts, unsigned n)
{
	while (n--)
		cuts[n].at->pNext = cuts[n].was;
}

static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceProperties(VkPhysicalDevice pd, VkPhysicalDeviceProperties *p)
{
	NEXT(GetPhysicalDeviceProperties)(pd, p);
	p->apiVersion = VK_MAKE_API_VERSION(0, 1, 1, 128);
}
static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceProperties2(VkPhysicalDevice pd, VkPhysicalDeviceProperties2 *p)
{
	struct cut cuts[32];
	unsigned n = cut_chain(p, cuts, 32);
	NEXT(GetPhysicalDeviceProperties2)(pd, p);
	uncut(cuts, n);
	p->properties.apiVersion = VK_MAKE_API_VERSION(0, 1, 1, 128);
}
static void mask(VkPhysicalDeviceFeatures *f)
{
	f->geometryShader = f->tessellationShader = f->logicOp = f->drawIndirectFirstInstance = f->depthBounds = VK_FALSE;
	f->wideLines = f->multiViewport = f->textureCompressionBC = f->occlusionQueryPrecise = VK_FALSE;
	f->pipelineStatisticsQuery = f->shaderTessellationAndGeometryPointSize = f->shaderStorageImageExtendedFormats = VK_FALSE;
	f->shaderStorageImageMultisample = f->shaderStorageImageReadWithoutFormat = VK_FALSE;
	f->shaderFloat64 = f->shaderInt64 = f->shaderResourceResidency = f->shaderResourceMinLod = VK_FALSE;
	f->sparseBinding = f->sparseResidencyBuffer = f->sparseResidencyImage2D = f->sparseResidencyImage3D = VK_FALSE;
	f->sparseResidencyAliased = f->variableMultisampleRate = VK_FALSE;
}
static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFeatures(VkPhysicalDevice pd, VkPhysicalDeviceFeatures *f)
{
	NEXT(GetPhysicalDeviceFeatures)(pd, f);
	mask(f);
}
static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFeatures2(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2 *f)
{
	struct cut cuts[64];
	unsigned n = cut_chain(f, cuts, 64);
	NEXT(GetPhysicalDeviceFeatures2)(pd, f);
	uncut(cuts, n);
	mask(&f->features);
}
static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceFormatProperties2(VkPhysicalDevice pd, VkFormat f, VkFormatProperties2 *p)
{
	void *next = p->pNext;
	p->pNext = NULL;
	NEXT(GetPhysicalDeviceFormatProperties2)(pd, f, p);
	p->pNext = next;
}
static bool is_kept(const char *name)
{
	for (unsigned i = 0; i < COUNT(kept); i++)
		if (!strcmp(name, kept[i]))
			return true;
	return false;
}
static VKAPI_ATTR VkResult VKAPI_CALL EnumerateDeviceExtensionProperties(VkPhysicalDevice pd, const char *layer, uint32_t *n,
                                                                         VkExtensionProperties *p)
{
	uint32_t all = 0, m = 0, room = p ? *n : 0;
	NEXT(EnumerateDeviceExtensionProperties)(pd, NULL, &all, NULL);
	VkExtensionProperties *e = calloc(all + 1, sizeof(*e));
	NEXT(EnumerateDeviceExtensionProperties)(pd, NULL, &all, e);
	for (uint32_t i = 0; i < all && !(layer && strstr(layer, "hide11")); i++)
		if (is_kept(e[i].extensionName)) {
			if (m < room)
				p[m] = e[i];
			m++;
		}
	free(e);
	*n = p && m > room ? room : m;
	return p && m > room ? VK_INCOMPLETE : VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *a, VkInstance *out)
{
	VkLayerInstanceCreateInfo *l = (void *)ci->pNext;
	while (l && !(l->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && l->function == VK_LAYER_LINK_INFO))
		l = (void *)l->pNext;
	if (!l)
		return VK_ERROR_INITIALIZATION_FAILED;
	g_gipa = l->u.pLayerInfo->pfnNextGetInstanceProcAddr;
	l->u.pLayerInfo = l->u.pLayerInfo->pNext;
	if (ci->pApplicationInfo && ci->pApplicationInfo->apiVersion >= VK_API_VERSION_1_2 && getenv("HIDE11_STRICT"))
		LEAK("an instance of a later version");
	VkResult r = ((PFN_vkCreateInstance)g_gipa(NULL, "vkCreateInstance"))(ci, a, out);
	if (r == VK_SUCCESS)
		g_instance = *out;
	return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo *ci,
                                                   const VkAllocationCallbacks *a, VkDevice *out)
{
	for (uint32_t i = 0; i < ci->enabledExtensionCount; i++)
		if (!is_kept(ci->ppEnabledExtensionNames[i])) {
			fprintf(stderr, "hide11: %s is not there\n", ci->ppEnabledExtensionNames[i]);
			return VK_ERROR_EXTENSION_NOT_PRESENT;
		}
	for (const VkBaseInStructure *s = ci->pNext; s; s = s->pNext)
		if (!known(s->sType) && !(s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES &&
		                          !((const VkPhysicalDeviceTimelineSemaphoreFeatures *)s)->timelineSemaphore))
			LEAK("vkCreateDevice with a structure of type %d", s->sType);
	VkLayerDeviceCreateInfo *l = (void *)ci->pNext;
	while (l && !(l->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && l->function == VK_LAYER_LINK_INFO))
		l = (void *)l->pNext;
	if (!l)
		return VK_ERROR_INITIALIZATION_FAILED;
	g_gdpa = l->u.pLayerInfo->pfnNextGetDeviceProcAddr;
	l->u.pLayerInfo = l->u.pLayerInfo->pNext;
	VkResult r = NEXT(CreateDevice)(pd, ci, a, out);
	if (r == VK_SUCCESS)
		g_device = *out;
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateShaderModule(VkDevice d, const VkShaderModuleCreateInfo *ci,
                                                         const VkAllocationCallbacks *a, VkShaderModule *out)
{
	if (ci->codeSize >= 20 && ci->pCode[1] > 0x00010300)
		LEAK("a shader in SPIR-V 1.%u", ci->pCode[1] >> 8 & 255);
	return NEXT_DEV(CreateShaderModule)(d, ci, a, out);
}
static VKAPI_ATTR VkResult VKAPI_CALL CreateFramebuffer(VkDevice d, const VkFramebufferCreateInfo *ci,
                                                        const VkAllocationCallbacks *a, VkFramebuffer *out)
{
	if (ci->flags)
		LEAK("an imageless framebuffer");
	return NEXT_DEV(CreateFramebuffer)(d, ci, a, out);
}
static VKAPI_ATTR VkResult VKAPI_CALL CreateGraphicsPipelines(VkDevice d, VkPipelineCache c, uint32_t n,
                                                              const VkGraphicsPipelineCreateInfo *ci,
                                                              const VkAllocationCallbacks *a, VkPipeline *out)
{
	for (uint32_t i = 0; i < n; i++) {
		if (!ci[i].renderPass)
			LEAK("a pipeline without a render pass");
		for (uint32_t k = 0; ci[i].pDynamicState && k < ci[i].pDynamicState->dynamicStateCount; k++)
			if (ci[i].pDynamicState->pDynamicStates[k] >= 1000267000 && ci[i].pDynamicState->pDynamicStates[k] != 1000259000)
				LEAK("dynamic state %d", ci[i].pDynamicState->pDynamicStates[k]);
	}
	return NEXT_DEV(CreateGraphicsPipelines)(d, c, n, ci, a, out);
}
static VKAPI_ATTR VkResult VKAPI_CALL CreateSemaphore(VkDevice d, const VkSemaphoreCreateInfo *ci, const VkAllocationCallbacks *a,
                                                      VkSemaphore *out)
{
	for (const VkBaseInStructure *s = ci->pNext; s; s = s->pNext)
		if (s->sType == VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO &&
		    ((const VkSemaphoreTypeCreateInfo *)s)->semaphoreType == VK_SEMAPHORE_TYPE_TIMELINE)
			LEAK("a timeline semaphore");
	return NEXT_DEV(CreateSemaphore)(d, ci, a, out);
}
static VKAPI_ATTR VkResult VKAPI_CALL WaitForFences(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t timeout)
{
	return NEXT_DEV(WaitForFences)(d, n, f, all, timeout == UINT64_MAX ? 0 : timeout);
}

#define HOOKS(H)                                                                                                       \
	H(CreateShaderModule) H(CreateFramebuffer) H(CreateGraphicsPipelines) H(CreateSemaphore) H(WaitForFences)

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice d, const char *name)
{
	if (hidden_function(name))
		return NULL;
	if (!strcmp(name, "vkGetDeviceProcAddr"))
		return (PFN_vkVoidFunction)GetDeviceProcAddr;
#define H(f)                                                                                                           \
	if (!strcmp(name, "vk" #f))                                                                                    \
		return (PFN_vkVoidFunction)f;
	HOOKS(H)
	return g_gdpa(d, name);
}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance in, const char *name)
{
	H(CreateInstance)
	if (!strcmp(name, "vkGetInstanceProcAddr"))
		return (PFN_vkVoidFunction)GetInstanceProcAddr;
	if (!in || hidden_function(name))
		return NULL;
	H(CreateDevice)
	H(GetDeviceProcAddr)
	H(EnumerateDeviceExtensionProperties)
	H(GetPhysicalDeviceProperties)
	H(GetPhysicalDeviceFeatures)
	HOOKS(H)
#undef H
#define H2(f)                                                                                                          \
	if (!strcmp(name, "vk" #f) || !strcmp(name, "vk" #f "KHR"))                                                    \
		return (PFN_vkVoidFunction)f;
	H2(GetPhysicalDeviceProperties2)
	H2(GetPhysicalDeviceFeatures2)
	H2(GetPhysicalDeviceFormatProperties2)
	return g_gipa(in, name);
}

__attribute__((visibility("default"))) VKAPI_ATTR VkResult VKAPI_CALL
vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface *v)
{
	v->loaderLayerInterfaceVersion = 2;
	v->pfnGetInstanceProcAddr = GetInstanceProcAddr;
	v->pfnGetDeviceProcAddr = GetDeviceProcAddr;
	v->pfnGetPhysicalDeviceProcAddr = NULL;
	return VK_SUCCESS;
}
