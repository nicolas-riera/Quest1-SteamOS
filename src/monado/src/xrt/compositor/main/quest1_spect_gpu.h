// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief The GPU's part of the spectator's picture (comp_window_mdp_spect.c): one NV12 frame drawn in one go into the memory the video
 * encoder reads. No Monado and nothing of Android's in here: test_spect_gpu.c draws with it on Mesa's software Vulkan.
 *
 * - A Vulkan device of its own, used by one thread. Its queue has vrcompositor's priority, one below the warp's (kgsl's ring 1, see
 *   src/vklayer-steamvr/quest1_gpu_ring.h): on the warp's own queue, as until 2026-12-24, the picture went before everything else. The
 *   rings below would be cheaper still for vrcompositor, but the pass reads one of its images, which stays taken until the pass is done.
 * - The picture is composed in RGB in an image of its own, then made NV12: the encoder's memory seen as an RGBA picture 320 pixels wide, a
 *   pixel four lumas, and under them two pairs of U and V. One target of the driver's most common format, no planes to copy together. For
 *   a day one pass did both, composing four pixels in one of its own: "the fewest pixels to shade", but the four copies of the composition
 *   leave the Adreno few registers to run pixels side by side with. See docs/streaming.md for what each scene took, one way and the other.
 * - Drawn in bands, a render pass each: the GPU leaves a lower ring's work for the warp's between two passes, never inside one.
 */
#pragma once

#include "quest1_ctrls_spv.h"
#include "quest1_spect_page.h"
#include "quest1_spect_spv.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

//! The target's width, and what of it is luma: SPECT_H rows, then SPECT_H / 2 of U and V from the row the encoder has them at
#define SPECT_TW (SPECT_W / 4)
//! Rows a band. A pass by itself costs 0.05 ms, and Monado's warp waits for the end of one: 0.4 ms at most with the heaviest picture.
#define SPECT_BAND 240
//! The layout the sources come in, for the driver: what they hold is another program's, and stays (as the warp's)
#ifndef SPECT_SOURCE_LAYOUT
#define SPECT_SOURCE_LAYOUT VK_IMAGE_LAYOUT_UNDEFINED
#endif

#define SPECT_VK_INSTANCE(X)                                                                                                   \
	X(CreateDevice) X(GetDeviceProcAddr) X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceQueueFamilyProperties)        \
	X(EnumerateDeviceExtensionProperties) X(GetPhysicalDeviceProperties)
#define SPECT_VK_DEVICE(X)                                                                                                     \
	X(DestroyDevice) X(GetDeviceQueue) X(CreateImage) X(DestroyImage) X(CreateImageView) X(DestroyImageView) X(CreateBuffer)   \
	X(DestroyBuffer) X(GetImageMemoryRequirements) X(GetBufferMemoryRequirements) X(AllocateMemory) X(FreeMemory)              \
	X(BindImageMemory) X(BindBufferMemory) X(MapMemory) X(InvalidateMappedMemoryRanges) X(CreateSampler) X(DestroySampler)     \
	X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreateDescriptorPool) X(DestroyDescriptorPool)                \
	X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreatePipelineLayout) X(DestroyPipelineLayout) X(CreateRenderPass)     \
	X(DestroyRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer) X(CreateShaderModule) X(DestroyShaderModule)               \
	X(CreateGraphicsPipelines) X(DestroyPipeline) X(CreatePipelineCache) X(DestroyPipelineCache) X(GetPipelineCacheData)       \
	X(CreateCommandPool) X(DestroyCommandPool) X(ResetCommandPool)                                                             \
	X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) X(CreateFence) X(DestroyFence) X(ResetFences)          \
	X(WaitForFences) X(CreateQueryPool) X(DestroyQueryPool) X(GetQueryPoolResults) X(QueueSubmit) X(DeviceWaitIdle)            \
	X(CmdResetQueryPool) X(CmdWriteTimestamp) X(CmdPipelineBarrier) X(CmdBindDescriptorSets) X(CmdBindPipeline)                \
	X(CmdBindVertexBuffers) X(CmdPushConstants) X(CmdSetViewport) X(CmdSetScissor) X(CmdDraw) X(CmdBeginRenderPass) X(CmdEndRenderPass)            \
	X(CmdCopyImageToBuffer)

struct spect_vk
{
#define X(n) PFN_vk##n n;
	SPECT_VK_INSTANCE(X)
	SPECT_VK_DEVICE(X)
#undef X
};

//! What the shaders read (std140): quest1_spect_spv.h's S
struct spect_params
{
	float frame[3][4], stream[3][4]; //!< the two maps of quest1_spect_map.h
	float crop[4];                   //!< the crop's corner and the size of an output pixel, in the frame's buffer
	float inside[4], place[4], tile[4];
	float key[4];   //!< key_lo, key_hi, key_min, key colour (8 more: SPECT_ROOM holds the room view)
	float scale[4]; //!< w: 0 linear picture, 1 sRGB, 2 sRGB and no colour work (trivial)
	float post[4];  //!< w: the floor
	float page[4];  //!< the panel's rectangle in the frame's buffer
	float size[4];
};

//! The pictures it is made of: the bindings of quest1_spect_spv.h
enum spect_source
{
	SPECT_FRAME = 0,
	SPECT_PAGE = 1,
	SPECT_HUD = 2,
	SPECT_PIC = 3,
	SPECT_ROOM = 4, //!< the room view behind a keyed picture, both eyes side by side, when it is not in the frame
	SPECT_SOURCES = 5,
};

//! A picture that is read, or drawn: an image over some memory
struct spect_image
{
	VkImage image;
	VkDeviceMemory mem;
	VkImageView view;
	VkFramebuffer fb; //!< a target's
};

//! The frame alone, then the picture under it by [chroma key: none, on, taken out as the picture was copied] + 3 * [empty frame]
#define SPECT_PIPES 7
static inline int
spect_pipe(bool pic, bool keyed, bool baked, bool empty)
{
	return pic ? 1 + (keyed ? 1 + baked : 0) + 3 * empty : 0;
}

//! What a picture is made of
struct spect_draw
{
	struct spect_params params;
	const struct spect_image *src[SPECT_SOURCES]; //!< NULL: not there
	bool keyed, baked, empty;         //!< baked: with keyed
	int hud[4];                       //!< the pixels the head-locked overlays may be in: x0, y0, x1, y1
	const struct q1d_page_half *page; //!< the panel left out of the frame (SPECT_PAGE its texture), or NULL
	const struct spect_image *ctrls;  //!< the controllers' picture, over all the rest (quest1_ctrls.h), or NULL
	float ctrls_map[3][4];            //!< where an output pixel is in it, as params.frame
	float ctrls_rows[2];              //!< this eye's first and last row in it
	int ctrls_rect[4];                //!< the pixels it can touch
};

struct spect_gpu
{
	struct spect_vk vk;
	VkPhysicalDevice phys;
	VkDevice dev; //!< not null: opened, all of it there
	VkQueue queue;
	uint32_t family;
	VkPhysicalDeviceMemoryProperties mem;
	float ts_period;
	bool high; //!< the queue has vrcompositor's priority

	VkSampler sampler;
	VkDescriptorSetLayout dsl;
	VkDescriptorPool dpool;
	VkDescriptorSet set, yuv_set;
	VkPipelineLayout layout;
	VkRenderPass rp;
	VkPipeline pipe[2][SPECT_PIPES]; //!< by [with the head-locked overlays]
	VkPipeline page[4];              //!< the cells of a panel, by [nothing under it, or a picture: chroma key none, on, taken out]
	VkPipeline yuv[2];               //!< luma, chroma
	VkDescriptorSetLayout ctrls_dsl;
	VkDescriptorSet ctrls_set;
	VkPipelineLayout ctrls_layout;
	VkPipeline ctrls;                //!< the controllers' picture
	struct spect_image rgb;          //!< the picture composed
	VkPipelineCache cache;              //!< what all of them were compiled to (spect_gpu_compiled)
	VkBuffer buf;                       //!< the parameters, then the cells' vertices (host visible, coherent)
	VkDeviceMemory buf_mem;
	uint8_t *map;
	VkCommandPool cpool;
	VkCommandBuffer cmd;
	VkFence fence;
	VkQueryPool qp;
};

#define SPECT_CELLS_AT 1024 //!< the vertices' place in `buf`

static uint32_t
spect_memory_type(const struct spect_gpu *G, uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags without)
{
	for (uint32_t i = 0; i < G->mem.memoryTypeCount; i++) {
		const VkMemoryPropertyFlags f = G->mem.memoryTypes[i].propertyFlags;
		if ((bits & (1u << i)) && (f & want) == want && (f & without) == 0) {
			return i;
		}
	}
	return UINT32_MAX;
}

static void
spect_image_free(struct spect_gpu *G, struct spect_image *m)
{
	if (m->fb != VK_NULL_HANDLE) G->vk.DestroyFramebuffer(G->dev, m->fb, NULL);
	if (m->view != VK_NULL_HANDLE) G->vk.DestroyImageView(G->dev, m->view, NULL);
	if (m->image != VK_NULL_HANDLE) G->vk.DestroyImage(G->dev, m->image, NULL);
	if (m->mem != VK_NULL_HANDLE) G->vk.FreeMemory(G->dev, m->mem, NULL);
	*m = (struct spect_image){0};
}

//! The view of m->image, and with `rows` the framebuffer over its first rows, `wide` pixels of each
static bool
spect_image_view(struct spect_gpu *G, struct spect_image *m, VkFormat format, bool swap_rb, uint32_t wide, uint32_t rows)
{
	VkImageViewCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = m->image,
	                            .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format,
	                            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	if (swap_rb) {
		ci.components = (VkComponentMapping){VK_COMPONENT_SWIZZLE_B, VK_COMPONENT_SWIZZLE_G, VK_COMPONENT_SWIZZLE_R,
		                                     VK_COMPONENT_SWIZZLE_A};
	}
	if (G->vk.CreateImageView(G->dev, &ci, NULL, &m->view) != VK_SUCCESS) {
		m->view = VK_NULL_HANDLE;
		return false;
	}
	VkFramebufferCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = G->rp, .attachmentCount = 1,
	                               .pAttachments = &m->view, .width = wide, .height = rows, .layers = 1};
	if (rows > 0 && G->vk.CreateFramebuffer(G->dev, &fci, NULL, &m->fb) != VK_SUCCESS) {
		m->fb = VK_NULL_HANDLE;
		return false;
	}
	return true;
}

//! A target in memory of the device's own. `usage`: what it is for besides
static bool
spect_target_make(struct spect_gpu *G, uint32_t wide, uint32_t rows, VkImageUsageFlags usage, struct spect_image *m)
{
	*m = (struct spect_image){0};
	VkImageCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
	                         .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {wide, rows, 1}, .mipLevels = 1, .arrayLayers = 1,
	                         .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
	                         .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | usage};
	if (G->vk.CreateImage(G->dev, &ici, NULL, &m->image) != VK_SUCCESS) {
		m->image = VK_NULL_HANDLE;
		return false;
	}
	VkMemoryRequirements mr;
	G->vk.GetImageMemoryRequirements(G->dev, m->image, &mr);
	VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
	                            .memoryTypeIndex = spect_memory_type(G, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0)};
	if (mai.memoryTypeIndex == UINT32_MAX || G->vk.AllocateMemory(G->dev, &mai, NULL, &m->mem) != VK_SUCCESS) {
		m->mem = VK_NULL_HANDLE;
	}
	if (m->mem == VK_NULL_HANDLE || G->vk.BindImageMemory(G->dev, m->image, m->mem, 0) != VK_SUCCESS ||
	    !spect_image_view(G, m, VK_FORMAT_R8G8B8A8_UNORM, false, wide, rows)) {
		spect_image_free(G, m);
		return false;
	}
	return true;
}

//! A buffer of memory the CPU sees. `cached`: that it reads quickly, and then `invalidate` says whether vkInvalidateMappedMemoryRanges
//! has to come first (the Adreno 540's HOST_CACHED|HOST_COHERENT type is write-combined in fact, 220 MB/s: the other one first)
static bool
spect_buffer_make(struct spect_gpu *G, VkDeviceSize size, VkBufferUsageFlags usage, bool cached, VkBuffer *buf, VkDeviceMemory *mem,
                  uint8_t **map, bool *invalidate)
{
	VkBufferCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
	*buf = VK_NULL_HANDLE, *mem = VK_NULL_HANDLE, *map = NULL;
	if (G->vk.CreateBuffer(G->dev, &ci, NULL, buf) != VK_SUCCESS) {
		*buf = VK_NULL_HANDLE;
		return false;
	}
	VkMemoryRequirements mr;
	G->vk.GetBufferMemoryRequirements(G->dev, *buf, &mr);
	const VkMemoryPropertyFlags vis = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, coh = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	uint32_t type = cached ? spect_memory_type(G, mr.memoryTypeBits, vis | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, coh) : UINT32_MAX;
	if (invalidate != NULL) {
		*invalidate = type != UINT32_MAX;
	}
	if (type == UINT32_MAX && cached) {
		type = spect_memory_type(G, mr.memoryTypeBits, vis | coh | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 0);
	}
	if (type == UINT32_MAX) {
		type = spect_memory_type(G, mr.memoryTypeBits, vis | coh, 0);
	}
	VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = type};
	void *p = NULL;
	if (type == UINT32_MAX || G->vk.AllocateMemory(G->dev, &mai, NULL, mem) != VK_SUCCESS) {
		*mem = VK_NULL_HANDLE;
	} else if (G->vk.BindBufferMemory(G->dev, *buf, *mem, 0) == VK_SUCCESS &&
	           G->vk.MapMemory(G->dev, *mem, 0, VK_WHOLE_SIZE, 0, &p) == VK_SUCCESS) {
		*map = p;
		return true;
	}
	G->vk.DestroyBuffer(G->dev, *buf, NULL);
	if (*mem != VK_NULL_HANDLE) G->vk.FreeMemory(G->dev, *mem, NULL);
	*buf = VK_NULL_HANDLE, *mem = VK_NULL_HANDLE;
	return false;
}

//! Everything goes, whatever of it was made. Its images are the caller's and go first (spect_image_free).
static void
spect_gpu_close(struct spect_gpu *G)
{
	const struct spect_vk *vk = &G->vk;
	if (G->dev != VK_NULL_HANDLE) {
		vk->DeviceWaitIdle(G->dev);
		spect_image_free(G, &G->rgb);
		for (int k = 0; k < 2 * SPECT_PIPES; k++) {
			const VkPipeline p = G->pipe[k / SPECT_PIPES][k % SPECT_PIPES];
			if (p != VK_NULL_HANDLE) vk->DestroyPipeline(G->dev, p, NULL);
		}
		for (int k = 0; k < 4; k++) {
			if (G->page[k] != VK_NULL_HANDLE) vk->DestroyPipeline(G->dev, G->page[k], NULL);
		}
		for (int k = 0; k < 2; k++) {
			if (G->yuv[k] != VK_NULL_HANDLE) vk->DestroyPipeline(G->dev, G->yuv[k], NULL);
		}
		if (G->ctrls != VK_NULL_HANDLE) vk->DestroyPipeline(G->dev, G->ctrls, NULL);
		if (G->ctrls_layout != VK_NULL_HANDLE) vk->DestroyPipelineLayout(G->dev, G->ctrls_layout, NULL);
		if (G->cache != VK_NULL_HANDLE) vk->DestroyPipelineCache(G->dev, G->cache, NULL);
		if (G->qp != VK_NULL_HANDLE) vk->DestroyQueryPool(G->dev, G->qp, NULL);
		if (G->fence != VK_NULL_HANDLE) vk->DestroyFence(G->dev, G->fence, NULL);
		if (G->cpool != VK_NULL_HANDLE) vk->DestroyCommandPool(G->dev, G->cpool, NULL);
		if (G->buf != VK_NULL_HANDLE) vk->DestroyBuffer(G->dev, G->buf, NULL);
		if (G->buf_mem != VK_NULL_HANDLE) vk->FreeMemory(G->dev, G->buf_mem, NULL);
		if (G->layout != VK_NULL_HANDLE) vk->DestroyPipelineLayout(G->dev, G->layout, NULL);
		if (G->dpool != VK_NULL_HANDLE) vk->DestroyDescriptorPool(G->dev, G->dpool, NULL);
		if (G->dsl != VK_NULL_HANDLE) vk->DestroyDescriptorSetLayout(G->dev, G->dsl, NULL);
		if (G->ctrls_dsl != VK_NULL_HANDLE) vk->DestroyDescriptorSetLayout(G->dev, G->ctrls_dsl, NULL);
		if (G->sampler != VK_NULL_HANDLE) vk->DestroySampler(G->dev, G->sampler, NULL);
		if (G->rp != VK_NULL_HANDLE) vk->DestroyRenderPass(G->dev, G->rp, NULL);
		vk->DestroyDevice(G->dev, NULL);
	}
	memset(G, 0, sizeof(*G));
}

static bool
spect_gpu_device(struct spect_gpu *G, PFN_vkGetInstanceProcAddr gipa, VkInstance inst)
{
	// (what importing the frames needs; those the driver has)
	static const char *const wanted[] = {
	    "VK_KHR_maintenance1",
	    "VK_KHR_get_memory_requirements2",
	    "VK_KHR_bind_memory2",
	    "VK_KHR_dedicated_allocation",
	    "VK_KHR_external_memory",
	    "VK_KHR_external_memory_fd",
	    "VK_KHR_image_format_list",
	    "VK_KHR_sampler_ycbcr_conversion",
	    "VK_EXT_queue_family_foreign",
	    "VK_ANDROID_external_memory_android_hardware_buffer",
	    VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME,
	};
	struct spect_vk *vk = &G->vk;
#define X(n)                                                                                                                   \
	vk->n = (PFN_vk##n)gipa(inst, "vk" #n);                                                                                    \
	if (vk->n == NULL) {                                                                                                       \
		return false;                                                                                                          \
	}
	SPECT_VK_INSTANCE(X)
#undef X
	vk->GetPhysicalDeviceMemoryProperties(G->phys, &G->mem);
	VkPhysicalDeviceProperties props;
	vk->GetPhysicalDeviceProperties(G->phys, &props);
	G->ts_period = props.limits.timestampPeriod;
	VkQueueFamilyProperties qf[8];
	uint32_t nq = 8, ne = 0, n = 0;
	vk->GetPhysicalDeviceQueueFamilyProperties(G->phys, &nq, qf);
	while (G->family < nq && !(qf[G->family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
		G->family++;
	}
	if (G->family >= nq || vk->EnumerateDeviceExtensionProperties(G->phys, NULL, &ne, NULL) != VK_SUCCESS) {
		return false;
	}
	VkExtensionProperties *have = calloc(ne + 1, sizeof(*have));
	const char *ext[sizeof(wanted) / sizeof(wanted[0])];
	if (have == NULL || vk->EnumerateDeviceExtensionProperties(G->phys, NULL, &ne, have) < 0) {
		free(have);
		return false;
	}
	for (size_t k = 0; k < sizeof(wanted) / sizeof(wanted[0]); k++) {
		for (uint32_t i = 0; i < ne; i++) {
			if (strcmp(have[i].extensionName, wanted[k]) == 0) {
				ext[n++] = wanted[k];
				break;
			}
		}
	}
	free(have);
	G->high = n > 0 && ext[n - 1] == wanted[sizeof(wanted) / sizeof(wanted[0]) - 1];
	const float one = 1.0f;
	const VkDeviceQueueGlobalPriorityCreateInfoEXT high = {
	    .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_EXT, .globalPriority = VK_QUEUE_GLOBAL_PRIORITY_HIGH_EXT};
	VkDeviceQueueCreateInfo qci = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = G->family,
	                               .queueCount = 1, .pQueuePriorities = &one};
	VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci,
	                          .enabledExtensionCount = n, .ppEnabledExtensionNames = ext};
	qci.pNext = G->high ? &high : NULL;
	if (vk->CreateDevice(G->phys, &dci, NULL, &G->dev) != VK_SUCCESS) {
		G->dev = VK_NULL_HANDLE;
		if (!G->high) {
			return false;
		}
		G->high = false; // (not permitted: the usual one)
		qci.pNext = NULL;
		if (vk->CreateDevice(G->phys, &dci, NULL, &G->dev) != VK_SUCCESS) {
			G->dev = VK_NULL_HANDLE;
			return false;
		}
	}
	bool all = true;
#define X(n)                                                                                                                   \
	vk->n = (PFN_vk##n)vk->GetDeviceProcAddr(G->dev, "vk" #n);                                                                 \
	all = all && vk->n != NULL;
	SPECT_VK_DEVICE(X)
#undef X
	if (!all) { // (none of it can be called)
		if (vk->DestroyDevice != NULL) {
			vk->DestroyDevice(G->dev, NULL);
		}
		G->dev = VK_NULL_HANDLE;
		return false;
	}
	vk->GetDeviceQueue(G->dev, G->family, 0, &G->queue);
	return true;
}

//! One pipeline: `cells` a panel's, else the whole picture's in its scissor. The constants: PIC, KEYED, EMPTY, PAGE, HUD, BAKED, CELLS; for the
//! second pair of shaders the first is CHROMA.
static VkResult
spect_make_pipe_in(struct spect_gpu *G, const VkShaderModule mod[2], const VkBool32 sv[7], VkPipelineLayout layout, bool over, VkPipeline *out)
{
	VkSpecializationMapEntry me[7];
	for (uint32_t k = 0; k < 7; k++) {
		me[k] = (VkSpecializationMapEntry){k, k * (uint32_t)sizeof(VkBool32), sizeof(VkBool32)};
	}
	const VkSpecializationInfo si[2] = {{1, me + 6, 7 * sizeof(VkBool32), sv}, {6, me, 7 * sizeof(VkBool32), sv}};
	const VkPipelineShaderStageCreateInfo st[2] = {
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, mod[0], "main", &si[0]},
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, mod[1], "main", &si[1]},
	};
	const VkVertexInputBindingDescription vb = {0, 4 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX};
	const VkVertexInputAttributeDescription va = {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0};
	const VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
	                                                 .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb,
	                                                 .vertexAttributeDescriptionCount = 1, .pVertexAttributeDescriptions = &va};
	const VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
	                                                   .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
	const VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
	                                              .viewportCount = 1, .scissorCount = 1};
	const VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
	                                                   .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
	                                                   .lineWidth = 1.0f};
	const VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
	                                                 .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
	// (`over`: premultiplied, over what is there)
	const VkPipelineColorBlendAttachmentState cba = {over, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
	                                                 VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_ADD, 0xf};
	const VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
	                                                .attachmentCount = 1, .pAttachments = &cba};
	const VkDynamicState dy[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	const VkPipelineDynamicStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
	                                             .dynamicStateCount = 2, .pDynamicStates = dy};
	const VkGraphicsPipelineCreateInfo ci = {
	    .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
	    .stageCount = 2,
	    .pStages = st,
	    .pVertexInputState = &vi,
	    .pInputAssemblyState = &ia,
	    .pViewportState = &vp,
	    .pRasterizationState = &rs,
	    .pMultisampleState = &ms,
	    .pColorBlendState = &cb,
	    .pDynamicState = &ds,
	    .layout = layout,
	    .renderPass = G->rp,
	};
	const VkResult r = G->vk.CreateGraphicsPipelines(G->dev, G->cache, 1, &ci, NULL, out);
	if (r != VK_SUCCESS) {
		*out = VK_NULL_HANDLE;
	}
	return r;
}

static VkResult
spect_make_pipe(struct spect_gpu *G, const VkShaderModule mod[2], const VkBool32 sv[7], VkPipeline *out)
{
	return spect_make_pipe_in(G, mod, sv, G->layout, false, out);
}

//! What the controllers' picture is drawn with: one texture, its places as push constants
static VkResult
spect_ctrls_objects(struct spect_gpu *G)
{
	const struct spect_vk *vk = &G->vk;
	const VkDescriptorSetLayoutBinding b = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
	const VkDescriptorSetLayoutCreateInfo dc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &b};
	VkResult r = vk->CreateDescriptorSetLayout(G->dev, &dc, NULL, &G->ctrls_dsl);
	const VkDescriptorSetAllocateInfo da = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = G->dpool,
	                                        .descriptorSetCount = 1, .pSetLayouts = &G->ctrls_dsl};
	if (r == VK_SUCCESS) r = vk->AllocateDescriptorSets(G->dev, &da, &G->ctrls_set);
	const VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16 * sizeof(float)};
	const VkPipelineLayoutCreateInfo pc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &G->ctrls_dsl,
	                                       .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
	if (r == VK_SUCCESS) r = vk->CreatePipelineLayout(G->dev, &pc, NULL, &G->ctrls_layout);
	const VkShaderModuleCreateInfo mc[2] = {
	    {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(q1_spect_ctrls_vert_spv), .pCode = q1_spect_ctrls_vert_spv},
	    {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(q1_spect_ctrls_frag_spv), .pCode = q1_spect_ctrls_frag_spv}};
	VkShaderModule mod[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
	for (int k = 0; k < 2 && r == VK_SUCCESS; k++) {
		r = vk->CreateShaderModule(G->dev, &mc[k], NULL, &mod[k]);
	}
	if (r == VK_SUCCESS) r = spect_make_pipe_in(G, mod, (const VkBool32[7]){0}, G->ctrls_layout, true, &G->ctrls);
	for (int k = 0; k < 2; k++) {
		if (mod[k] != VK_NULL_HANDLE) vk->DestroyShaderModule(G->dev, mod[k], NULL);
	}
	return r;
}

//! `compiled`, `size`: a pipeline cache's data from an earlier time (NULL: none)
static VkResult
spect_gpu_objects(struct spect_gpu *G, const void *compiled, size_t size)
{
	const struct spect_vk *vk = &G->vk;
	const VkPipelineCacheCreateInfo pcci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO, .initialDataSize = size,
	                                        .pInitialData = compiled};
	const VkPipelineCacheCreateInfo empty = {.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
	if (vk->CreatePipelineCache(G->dev, &pcci, NULL, &G->cache) != VK_SUCCESS &&
	    vk->CreatePipelineCache(G->dev, &empty, NULL, &G->cache) != VK_SUCCESS) {
		G->cache = VK_NULL_HANDLE; // (it works without one)
	}
	const VkSamplerCreateInfo sci = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
	                                 .magFilter = VK_FILTER_LINEAR,
	                                 .minFilter = VK_FILTER_LINEAR,
	                                 .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	                                 .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	                                 .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
	VkDescriptorSetLayoutBinding b[SPECT_SOURCES + 1];
	for (uint32_t k = 0; k < SPECT_SOURCES; k++) {
		b[k] = (VkDescriptorSetLayoutBinding){k, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
	}
	b[SPECT_SOURCES] = (VkDescriptorSetLayoutBinding){SPECT_SOURCES, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
	                                                  VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
	const VkDescriptorSetLayoutCreateInfo dslci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
	                                               .bindingCount = SPECT_SOURCES + 1, .pBindings = b};
	const VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * SPECT_SOURCES + 1},
	                                    {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2}};
	const VkDescriptorPoolCreateInfo dpci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 3,
	                                         .poolSizeCount = 2, .pPoolSizes = ps};
	VkResult r = vk->CreateSampler(G->dev, &sci, NULL, &G->sampler);
	if (r == VK_SUCCESS) r = vk->CreateDescriptorSetLayout(G->dev, &dslci, NULL, &G->dsl);
	if (r == VK_SUCCESS) r = vk->CreateDescriptorPool(G->dev, &dpci, NULL, &G->dpool);
	const VkDescriptorSetAllocateInfo dai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = G->dpool,
	                                         .descriptorSetCount = 1, .pSetLayouts = &G->dsl};
	if (r == VK_SUCCESS) r = vk->AllocateDescriptorSets(G->dev, &dai, &G->set);
	if (r == VK_SUCCESS) r = vk->AllocateDescriptorSets(G->dev, &dai, &G->yuv_set);
	const VkPipelineLayoutCreateInfo plci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
	                                         .pSetLayouts = &G->dsl};
	if (r == VK_SUCCESS) r = vk->CreatePipelineLayout(G->dev, &plci, NULL, &G->layout);
	// every pixel of a band is drawn; the other bands keep what they have
	const VkAttachmentDescription ad = {.format = VK_FORMAT_R8G8B8A8_UNORM,
	                                    .samples = VK_SAMPLE_COUNT_1_BIT,
	                                    .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
	                                    .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
	                                    .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
	                                    .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
	                                    .initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
	                                    .finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	const VkAttachmentReference ar = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	const VkSubpassDescription sp = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
	                                 .pColorAttachments = &ar};
	const VkRenderPassCreateInfo rpci = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
	                                     .pAttachments = &ad, .subpassCount = 1, .pSubpasses = &sp};
	if (r == VK_SUCCESS) r = vk->CreateRenderPass(G->dev, &rpci, NULL, &G->rp);
	VkShaderModule mod[4] = {VK_NULL_HANDLE};
	const VkShaderModuleCreateInfo mci[4] = {
	    {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(q1_spect_vert_spv), .pCode = q1_spect_vert_spv},
	    {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(q1_spect_frag_spv), .pCode = q1_spect_frag_spv},
	    {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(q1_yuv_vert_spv), .pCode = q1_yuv_vert_spv},
	    {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sizeof(q1_yuv_frag_spv), .pCode = q1_yuv_frag_spv}};
	for (int k = 0; k < 4 && r == VK_SUCCESS; k++) {
		r = vk->CreateShaderModule(G->dev, &mci[k], NULL, &mod[k]);
	}
	for (int k = 0; k < 2 * SPECT_PIPES && r == VK_SUCCESS; k++) {
		const int p = k % SPECT_PIPES - 1; // (0 to 5: a picture)
		const VkBool32 sv[7] = {p >= 0, p >= 0 && p % 3 > 0, p >= 3, false, k >= SPECT_PIPES, p >= 0 && p % 3 == 2, false};
		r = spect_make_pipe(G, mod, sv, &G->pipe[k / SPECT_PIPES][k % SPECT_PIPES]);
	}
	for (uint32_t k = 0; k < 4 && r == VK_SUCCESS; k++) {
		r = spect_make_pipe(G, mod, (const VkBool32[7]){k > 0, k > 1, false, true, false, k == 3, true}, &G->page[k]);
	}
	for (uint32_t k = 0; k < 2 && r == VK_SUCCESS; k++) {
		r = spect_make_pipe(G, mod + 2, (const VkBool32[7]){k}, &G->yuv[k]);
	}
	for (int k = 0; k < 4; k++) {
		if (mod[k] != VK_NULL_HANDLE) vk->DestroyShaderModule(G->dev, mod[k], NULL);
	}
	if (r == VK_SUCCESS) {
		r = spect_ctrls_objects(G);
	}
	if (r == VK_SUCCESS && !spect_target_make(G, SPECT_W, SPECT_H, VK_IMAGE_USAGE_SAMPLED_BIT, &G->rgb)) {
		r = VK_ERROR_OUT_OF_DEVICE_MEMORY;
	}
	const VkCommandPoolCreateInfo cpci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
	                                      .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, .queueFamilyIndex = G->family};
	const VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	const VkQueryPoolCreateInfo qpci = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP,
	                                    .queryCount = 2};
	if (r == VK_SUCCESS) r = vk->CreateCommandPool(G->dev, &cpci, NULL, &G->cpool);
	if (r == VK_SUCCESS) r = vk->CreateFence(G->dev, &fci, NULL, &G->fence);
	if (r == VK_SUCCESS) r = vk->CreateQueryPool(G->dev, &qpci, NULL, &G->qp);
	const VkCommandBufferAllocateInfo cai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = G->cpool,
	                                         .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
	if (r == VK_SUCCESS) r = vk->AllocateCommandBuffers(G->dev, &cai, &G->cmd);
	if (r == VK_SUCCESS && !spect_buffer_make(G, SPECT_CELLS_AT + SPECT_CELLS_FLOATS * sizeof(float),
	                                          VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, false, &G->buf,
	                                          &G->buf_mem, &G->map, NULL)) {
		r = VK_ERROR_OUT_OF_DEVICE_MEMORY;
	}
	if (r == VK_SUCCESS) {
		const VkDescriptorBufferInfo bi = {G->buf, 0, sizeof(struct spect_params)};
		const VkDescriptorImageInfo ii = {G->sampler, G->rgb.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		const VkWriteDescriptorSet w[2] = {
		    {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = G->set, .dstBinding = SPECT_SOURCES,
		     .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &bi},
		    {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = G->yuv_set, .dstBinding = 0,
		     .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii}};
		vk->UpdateDescriptorSets(G->dev, 2, w, 0, NULL);
	}
	return r;
}

//! What the pipelines were compiled to, for the next spect_gpu_open (free it). NULL: none
static void *
spect_gpu_compiled(struct spect_gpu *G, size_t *size)
{
	void *data = NULL;
	*size = 0;
	if (G->cache != VK_NULL_HANDLE && G->vk.GetPipelineCacheData(G->dev, G->cache, size, NULL) == VK_SUCCESS && *size > 0) {
		data = malloc(*size);
	}
	if (data != NULL && G->vk.GetPipelineCacheData(G->dev, G->cache, size, data) != VK_SUCCESS) {
		free(data);
		data = NULL;
	}
	return data;
}

//! A device on `phys` and everything the passes need (compiles its shaders without `compiled`, seconds of it: not for a thread with a deadline).
//! False: nothing was left.
static bool
spect_gpu_open(struct spect_gpu *G, PFN_vkGetInstanceProcAddr gipa, VkInstance inst, VkPhysicalDevice phys, const void *compiled, size_t size)
{
	memset(G, 0, sizeof(*G));
	G->phys = phys;
	if (!spect_gpu_device(G, gipa, inst) || spect_gpu_objects(G, compiled, size) != VK_SUCCESS) {
		spect_gpu_close(G);
		return false;
	}
	return true;
}

//! The part of a that is also in b, both x0, y0, x1, y1, as a scissor. False: none
static bool
spect_scissor(const int a[4], const int b[4], VkRect2D *out)
{
	const int x0 = a[0] > b[0] ? a[0] : b[0], y0 = a[1] > b[1] ? a[1] : b[1];
	const int x1 = a[2] < b[2] ? a[2] : b[2], y1 = a[3] < b[3] ? a[3] : b[3];
	if (x1 <= x0 || y1 <= y0) {
		return false;
	}
	*out = (VkRect2D){{x0, y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}};
	return true;
}

//! Of the head-locked overlays' rectangle in their buffer: the pixels they can touch, two around
static void
spect_hud_rect(const float hud[4], const float crop[4], int out[4])
{
	memset(out, 0, 4 * sizeof(int));
	if (!(hud[2] > hud[0] && hud[3] > hud[1])) {
		return;
	}
	out[0] = (int)fminf(fmaxf((hud[0] - crop[0]) / crop[2] - 2, 0), SPECT_W);
	out[1] = (int)fminf(fmaxf((hud[1] - crop[1]) / crop[3] - 2, 0), SPECT_H);
	out[2] = (int)fminf(fmaxf((hud[2] - crop[0]) / crop[2] + 2, 0), SPECT_W);
	out[3] = (int)fminf(fmaxf((hud[3] - crop[1]) / crop[3] + 2, 0), SPECT_H);
}

//! Draws one picture into `to`, U and V from row `uv_row`, and gives it to the GPU. `copy`: a buffer that gets it afterwards, or
//! VK_NULL_HANDLE. spect_gpu_wait comes next.
static VkResult
spect_gpu_draw(struct spect_gpu *G, const struct spect_draw *d, const struct spect_image *to, uint32_t uv_row, VkBuffer copy)
{
	const struct spect_vk *vk = &G->vk;
	const struct spect_image *any = d->src[SPECT_FRAME];
	const bool pic = d->src[SPECT_PIC] != NULL;
	VkDescriptorImageInfo ii[SPECT_SOURCES];
	VkWriteDescriptorSet w[SPECT_SOURCES];
	for (uint32_t k = 0; k < SPECT_SOURCES; k++) {
		ii[k] = (VkDescriptorImageInfo){G->sampler, (d->src[k] != NULL ? d->src[k] : any)->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		w[k] = (VkWriteDescriptorSet){.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = G->set, .dstBinding = k,
		                              .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		                              .pImageInfo = &ii[k]};
	}
	vk->UpdateDescriptorSets(G->dev, SPECT_SOURCES, w, 0, NULL);
	if (d->ctrls != NULL) {
		const VkDescriptorImageInfo ci = {G->sampler, d->ctrls->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		const VkWriteDescriptorSet cw = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = G->ctrls_set, .descriptorCount = 1,
		                                 .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ci};
		vk->UpdateDescriptorSets(G->dev, 1, &cw, 0, NULL);
	}
	struct spect_params p = d->params;
	p.size[0] = SPECT_W, p.size[1] = SPECT_H;
	int cells[4] = {0, 0, 0, 0};
	uint32_t ncells = 0;
	if (d->page != NULL && d->src[SPECT_PAGE] != NULL) {
		struct spect_map m;
		for (int k = 0; k < 3; k++) {
			memcpy(m.m[k], p.frame[k], sizeof(m.m[k]));
		}
		memcpy(p.page, d->page->rect, sizeof(p.page));
		ncells = spect_page_cells(d->page, &m, (float *)(void *)(G->map + SPECT_CELLS_AT), cells);
	}
	memcpy(G->map, &p, sizeof(p));

	const VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
	                                     .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
	const VkCommandBuffer cmd = G->cmd;
	VkResult r = vk->ResetCommandPool(G->dev, G->cpool, 0);
	if (r == VK_SUCCESS) r = vk->BeginCommandBuffer(cmd, &bi);
	if (r != VK_SUCCESS) {
		return r;
	}
	vk->CmdResetQueryPool(cmd, G->qp, 0, 2);
	vk->CmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, G->qp, 0);
	// the sources: written by other programs (as the warp takes them)
	VkImageMemoryBarrier ib[SPECT_SOURCES + 1];
	uint32_t nb = 0;
	for (uint32_t k = 0; k <= SPECT_SOURCES; k++) {
		const struct spect_image *from = k < SPECT_SOURCES ? d->src[k] : d->ctrls;
		if (from != NULL) {
			ib[nb++] = (VkImageMemoryBarrier){.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
			                                  .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
			                                  .dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
			                                  .oldLayout = SPECT_SOURCE_LAYOUT,
			                                  .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
			                                  .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			                                  .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			                                  .image = from->image,
			                                  .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
		}
	}
	vk->CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, nb, ib);
	VkImageMemoryBarrier tb = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
	                           .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
	                           .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	                           .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
	                           .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
	                           .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
	                           .image = G->rgb.image,
	                           .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	vk->CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL, 1,
	                       &tb);
	vk->CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G->layout, 0, 1, &G->set, 0, NULL);
	const VkDeviceSize at = SPECT_CELLS_AT;
	vk->CmdBindVertexBuffers(cmd, 0, 1, &G->buf, &at);
	const int variant = spect_pipe(pic, d->keyed, d->baked, d->empty);
	// around the panel's cells: above, below, left, right (without one: all of it is "below")
	const int around[4][4] = {{0, 0, SPECT_W, cells[1]}, {0, cells[3], SPECT_W, SPECT_H}, {0, cells[1], cells[0], cells[3]},
	                          {cells[2], cells[1], SPECT_W, cells[3]}};
	const VkViewport whole = {0, 0, SPECT_W, SPECT_H, 0, 1};
	vk->CmdSetViewport(cmd, 0, 1, &whole);
	for (int y = 0; y < SPECT_H; y += SPECT_BAND) {
		const int band[4] = {0, y, SPECT_W, y + SPECT_BAND};
		VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = G->rp, .framebuffer = G->rgb.fb};
		VkRect2D sc;
		spect_scissor(band, band, &rb.renderArea);
		vk->CmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
		vk->CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G->pipe[0][variant]);
		for (int k = 0; k < 4; k++) {
			if (spect_scissor(around[k], band, &sc)) {
				vk->CmdSetScissor(cmd, 0, 1, &sc);
				vk->CmdDraw(cmd, 3, 1, 0, 0);
			}
		}
		if (d->src[SPECT_HUD] != NULL && spect_scissor(d->hud, band, &sc)) {
			vk->CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G->pipe[1][variant]);
			vk->CmdSetScissor(cmd, 0, 1, &sc);
			vk->CmdDraw(cmd, 3, 1, 0, 0);
		}
		if (ncells > 0 && spect_scissor(cells, band, &sc)) {
			vk->CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G->page[pic ? 1 + (d->keyed ? 1 + d->baked : 0) : 0]);
			vk->CmdSetScissor(cmd, 0, 1, &sc);
			vk->CmdDraw(cmd, ncells, 1, 0, 0);
		}
		if (d->ctrls != NULL && spect_scissor(d->ctrls_rect, band, &sc)) { // over all of it, as the warp has them
			float pc[16];
			memcpy(pc, d->ctrls_map, 12 * sizeof(float));
			pc[12] = d->ctrls_rows[0], pc[13] = d->ctrls_rows[1], pc[14] = SPECT_W, pc[15] = SPECT_H;
			vk->CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G->ctrls);
			vk->CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G->ctrls_layout, 0, 1, &G->ctrls_set, 0, NULL);
			vk->CmdPushConstants(cmd, G->ctrls_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), pc);
			vk->CmdSetScissor(cmd, 0, 1, &sc);
			vk->CmdDraw(cmd, 3, 1, 0, 0);
			vk->CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G->layout, 0, 1, &G->set, 0, NULL);
		}
		vk->CmdEndRenderPass(cmd);
	}
	// then NV12 of it, luma and chroma
	VkImageMemoryBarrier two[2] = {tb, tb};
	two[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, two[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
	two[0].oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, two[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	tb.image = two[1].image = to->image;
	vk->CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
	                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL, 2, two);
	vk->CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G->layout, 0, 1, &G->yuv_set, 0, NULL);
	for (int k = 0; k < 2; k++) {
		const VkRenderPassBeginInfo rb = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = G->rp, .framebuffer = to->fb,
		                                  .renderArea = {{0, k ? (int32_t)uv_row : 0}, {SPECT_TW, SPECT_H >> k}}};
		vk->CmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
		const VkViewport vp = {0, (float)rb.renderArea.offset.y, SPECT_TW, (float)(SPECT_H >> k), 0, 1};
		vk->CmdSetViewport(cmd, 0, 1, &vp);
		vk->CmdSetScissor(cmd, 0, 1, &rb.renderArea);
		vk->CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, G->yuv[k]);
		vk->CmdDraw(cmd, 3, 1, 0, 0);
		vk->CmdEndRenderPass(cmd);
	}
	tb.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	tb.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	if (copy == VK_NULL_HANDLE) { // to the encoder, another device's
		tb.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
		tb.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		vk->CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL,
		                       1, &tb);
	} else {
		tb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
		tb.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
		vk->CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1,
		                       &tb);
		const VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
		                             .imageExtent = {SPECT_TW, uv_row + SPECT_H / 2, 1}};
		vk->CmdCopyImageToBuffer(cmd, to->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, copy, 1, &c);
		const VkBufferMemoryBarrier bb = {.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
		                                  .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
		                                  .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
		                                  .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		                                  .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		                                  .buffer = copy,
		                                  .size = VK_WHOLE_SIZE};
		vk->CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &bb, 0, NULL);
	}
	vk->CmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, G->qp, 1);
	r = vk->EndCommandBuffer(cmd);
	const VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
	return r == VK_SUCCESS ? vk->QueueSubmit(G->queue, 1, &si, G->fence) : r;
}

//! Until the GPU is done with spect_gpu_draw's picture; ms: from its start to its end, with what went before it in between.
//! VK_TIMEOUT: it still works on it, to be called again.
static VkResult
spect_gpu_wait(struct spect_gpu *G, uint64_t timeout_ns, double *ms)
{
	const VkResult r = G->vk.WaitForFences(G->dev, 1, &G->fence, VK_TRUE, timeout_ns);
	if (r != VK_SUCCESS) {
		return r;
	}
	uint64_t ts[2] = {0, 0};
	*ms = G->vk.GetQueryPoolResults(G->dev, G->qp, 0, 2, sizeof(ts), ts, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS
	          ? (double)(ts[1] - ts[0]) * G->ts_period * 1e-6
	          : 0;
	return G->vk.ResetFences(G->dev, 1, &G->fence);
}
