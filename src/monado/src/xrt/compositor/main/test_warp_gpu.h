// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
/*!
 * @file
 * @brief For the tests that draw a warp of the panels with its committed shaders (test_page_join.c, test_edge_fill.c), on any Vulkan device:
 * a panel's picture, its grid through the lens, the frame's and the picture's buffers. Linux alone, with Vulkan's headers.
 *
 * With Q1_REAL_MESH the grid is Monado's own (warp_build_mesh, which tests/test_warp_mesh.py takes out of its file), else one much like it.
 */
#pragma once

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quest1_warp_edge.h"

#define W 1440 // a panel
#define H 1600
#define EW 1216 // an eye's buffer
#define EH 1344
#define GRID 40
#define UPLOAD (2560 * 2800 * 4) // the largest image
#define NV ((GRID + 1) * (GRID + 1))

#define FUNCS(X)                                                                                                       \
	X(GetPhysicalDeviceMemoryProperties) X(GetDeviceQueue) X(CreateImage) X(CreateImageView) X(CreateBuffer)           \
	X(GetImageMemoryRequirements) X(GetBufferMemoryRequirements) X(AllocateMemory) X(BindImageMemory)                  \
	X(BindBufferMemory) X(MapMemory) X(CreateSampler) X(CreateDescriptorSetLayout) X(CreateDescriptorPool)             \
	X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreatePipelineLayout) X(CreateRenderPass) X(CreateFramebuffer) \
	X(CreateShaderModule) X(CreateGraphicsPipelines) X(CreateCommandPool) X(AllocateCommandBuffers)                    \
	X(BeginCommandBuffer) X(EndCommandBuffer) X(CmdPipelineBarrier) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer)    \
	X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdBindVertexBuffers)      \
	X(CmdBindIndexBuffer) X(CmdPushConstants) X(CmdDrawIndexed) X(QueueSubmit) X(QueueWaitIdle)
#define X(n) static PFN_vk##n vk##n;
FUNCS(X)
#undef X

static VkDevice dev;
static VkQueue queue;
static VkCommandBuffer cmd;
static VkPhysicalDeviceMemoryProperties mem_props;

#define OK(e)                                                                                                          \
	do {                                                                                                               \
		VkResult r_ = (e);                                                                                             \
		if (r_ != VK_SUCCESS) {                                                                                        \
			fprintf(stderr, "%s:%d: %s: %d\n", __FILE__, __LINE__, #e, r_);                                            \
			exit(1);                                                                                                   \
		}                                                                                                              \
	} while (0)

static VkDeviceMemory
memory(VkMemoryRequirements mr, VkMemoryPropertyFlags want)
{
	uint32_t type = 0;
	while (type < mem_props.memoryTypeCount &&
	       (!(mr.memoryTypeBits & (1u << type)) || (mem_props.memoryTypes[type].propertyFlags & want) != want)) {
		type++;
	}
	VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = type};
	VkDeviceMemory m;
	OK(vkAllocateMemory(dev, &mai, NULL, &m));
	return m;
}

static VkBuffer
buffer(VkDeviceSize size, VkBufferUsageFlags usage, void **map)
{
	VkBufferCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
	VkBuffer b;
	OK(vkCreateBuffer(dev, &ci, NULL, &b));
	VkMemoryRequirements mr;
	vkGetBufferMemoryRequirements(dev, b, &mr);
	VkDeviceMemory m = memory(mr, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	OK(vkBindBufferMemory(dev, b, m, 0));
	OK(vkMapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, map));
	return b;
}

static VkImageView
image(uint32_t w, uint32_t h, VkImageUsageFlags usage, VkImage *img)
{
	VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
	                        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1,
	                        .samples = VK_SAMPLE_COUNT_1_BIT, .usage = usage};
	OK(vkCreateImage(dev, &ci, NULL, img));
	VkMemoryRequirements mr;
	vkGetImageMemoryRequirements(dev, *img, &mr);
	OK(vkBindImageMemory(dev, *img, memory(mr, 0), 0));
	VkImageViewCreateInfo vci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
	                             .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	VkImageView v;
	OK(vkCreateImageView(dev, &vci, NULL, &v));
	return v;
}

static void
begin(void)
{
	VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	OK(vkBeginCommandBuffer(cmd, &bi));
}

static void
submit(void)
{
	OK(vkEndCommandBuffer(cmd));
	VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
	OK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
	OK(vkQueueWaitIdle(queue));
}

static void
fill(VkImage img, VkBuffer from, uint32_t w, uint32_t h)
{
	VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
	                          .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .image = img,
	                          .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	const VkPipelineStageFlags all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	begin();
	vkCmdPipelineBarrier(cmd, all, all, 0, 0, NULL, 0, NULL, 1, &b);
	VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {w, h, 1}};
	vkCmdCopyBufferToImage(cmd, from, img, b.newLayout, 1, &c);
	b.srcAccessMask = b.dstAccessMask, b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
	b.oldLayout = b.newLayout, b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	vkCmdPipelineBarrier(cmd, all, all, 0, 0, NULL, 0, NULL, 1, &b);
	submit();
}

static VkSampler
sampler(VkSamplerAddressMode mode)
{
	VkSamplerCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR,
	                          .minFilter = VK_FILTER_LINEAR, .addressModeU = mode, .addressModeV = mode, .addressModeW = mode,
	                          .borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK};
	VkSampler s;
	OK(vkCreateSampler(dev, &ci, NULL, &s));
	return s;
}

static VkShaderModule
module(const uint32_t *code, size_t size)
{
	VkShaderModuleCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = code};
	VkShaderModule m;
	OK(vkCreateShaderModule(dev, &ci, NULL, &m));
	return m;
}

// the eyes' views, tangents, by the panel's half: the right eye's, the left one's
static const float eye_l[2] = {-0.9004f, -1.2799f}, eye_r[2] = {1.2799f, 0.9004f}, eye_u = 1.0724f, eye_d = -1.3270f;

//! The rotation of the head by so many degrees, row-major
static void
rotation(float yaw, float pitch, float roll, float m[9])
{
	const float k = 3.14159265f / 180, cy = cosf(yaw * k), sy = sinf(yaw * k), cp = cosf(pitch * k), sp = sinf(pitch * k);
	const float cr = cosf(roll * k), sr = sinf(roll * k);
	const float r[9] = {cy * cr + sy * sp * sr, -cy * sr + sy * sp * cr, sy * cp, cp * sr, cp * cr, -sp,
	                    -sy * cr + cy * sp * sr, sy * sr + cy * sp * cr, cy * cp};
	memcpy(m, r, sizeof(r));
}

#ifdef Q1_REAL_MESH
#include Q1_REAL_MESH // mesh(h, yaw, pitch, roll, out)
#else
//! The grid of half h through a lens much like the headset's, its three colours apart, the head turned by so many degrees since the frame
static void
mesh(int h, float yaw, float pitch, float roll, float *out)
{
	const float tl = eye_l[h], tr = eye_r[h], side = h == 0 ? 1 : -1;
	float m[9];
	rotation(yaw, pitch, roll, m);
	for (int j = 0; j <= GRID; j++) {
		for (int i = 0; i <= GRID; i++) {
			float *v = out + 8 * (j * (GRID + 1) + i);
			v[0] = 2.0f * (float)i / GRID - 1, v[1] = 2.0f * (float)j / GRID - 1;
			const float x = 0.763f * v[0] + 0.077f * side, y = -0.848f * v[1] - 0.07f, r2 = x * x + y * y, s = 1 + 0.36f * r2 + 0.35f * r2 * r2;
			const bool seen = q1_warp_edge_seen(x * s, y * s, tl, tr, eye_d, eye_u);
			for (int c = 0; c < 3; c++) {
				const float q = s * (c == 0 ? 0.996f - 0.007f * r2 : c == 1 ? 1 : 1.006f + 0.02f * r2), d[3] = {x * q, y * q, -1};
				const float e = -(m[6] * d[0] + m[7] * d[1] + m[8] * d[2]);
				v[2 + 2 * c] = q1_warp_edge_fill(((m[0] * d[0] + m[1] * d[1] + m[2] * d[2]) / e - tl) / (tr - tl), seen, 0.5f / EW);
				v[3 + 2 * c] = q1_warp_edge_fill((eye_u - (m[3] * d[0] + m[4] * d[1] + m[5] * d[2]) / e) / (eye_u - eye_d), seen, 0.5f / EH);
			}
		}
	}
}
#endif

static VkImage target;
static uint8_t *out, *up; //!< the panel's picture after draw(), and what goes to an image with fill(img, upload, ...)
static VkBuffer readback, upload, vbuf, ibuf;
static float *verts;    //!< three meshes: the frame's places, the picture's, a panel's or the head-locked overlays'
static uint16_t *idx;
static VkRenderPass rp;
static VkFramebuffer fb;
static VkDescriptorSet set;
static VkPipelineLayout pl;
static VkSampler border, edged; //!< the frame's (opaque black beyond it), and the others' (their edge), as warp_make's and warp_compose_init's

//! False: no Vulkan device here (said so)
static bool
gpu_open(void)
{
	void *lib = dlopen("libvulkan.so.1", RTLD_NOW);
	PFN_vkGetInstanceProcAddr gipa = lib ? (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr") : NULL;
	PFN_vkCreateInstance create_instance = gipa ? (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance") : NULL;
	VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0};
	VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
	VkInstance inst;
	VkPhysicalDevice phys;
	uint32_t n = 1;
	if (!create_instance || create_instance(&ici, NULL, &inst) != VK_SUCCESS ||
	    ((PFN_vkEnumeratePhysicalDevices)gipa(inst, "vkEnumeratePhysicalDevices"))(inst, &n, &phys) < 0 || n == 0) {
		printf("no Vulkan device: skipped\n");
		return false;
	}
	const float prio = 1;
	VkDeviceQueueCreateInfo qci = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
	                               .pQueuePriorities = &prio}; // (family 0 draws on every driver this runs on)
	VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci};
	if (((PFN_vkCreateDevice)gipa(inst, "vkCreateDevice"))(phys, &dci, NULL, &dev) != VK_SUCCESS) {
		printf("no Vulkan device: skipped\n");
		return false;
	}
#define X(n) vk##n = (PFN_vk##n)gipa(inst, "vk" #n);
	FUNCS(X)
#undef X
	vkGetPhysicalDeviceMemoryProperties(phys, &mem_props);
	vkGetDeviceQueue(dev, 0, 0, &queue);
	VkCommandPoolCreateInfo cpci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
	                                .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
	VkCommandPool pool;
	OK(vkCreateCommandPool(dev, &cpci, NULL, &pool));
	VkCommandBufferAllocateInfo cbai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 1};
	OK(vkAllocateCommandBuffers(dev, &cbai, &cmd));

	VkImageView target_view = image(W, H, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &target);
	readback = buffer(W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, (void **)&out);
	upload = buffer(UPLOAD, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, (void **)&up);
	vbuf = buffer(3 * NV * 8 * sizeof(float), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, (void **)&verts);
	ibuf = buffer(GRID * GRID * 6 * sizeof(uint16_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, (void **)&idx);
	VkAttachmentDescription att = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
	                               .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
	VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	VkSubpassDescription sub = {.colorAttachmentCount = 1, .pColorAttachments = &ref};
	VkRenderPassCreateInfo rpci = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &att,
	                               .subpassCount = 1, .pSubpasses = &sub};
	OK(vkCreateRenderPass(dev, &rpci, NULL, &rp));
	VkFramebufferCreateInfo fbci = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1,
	                                .pAttachments = &target_view, .width = W, .height = H, .layers = 1};
	OK(vkCreateFramebuffer(dev, &fbci, NULL, &fb));

	VkDescriptorSetLayoutBinding b[4];
	for (uint32_t i = 0; i < 4; i++) {
		b[i] = (VkDescriptorSetLayoutBinding){i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
	}
	VkDescriptorSetLayoutCreateInfo dslci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 4, .pBindings = b};
	VkDescriptorSetLayout dsl;
	OK(vkCreateDescriptorSetLayout(dev, &dslci, NULL, &dsl));
	VkDescriptorPoolSize psz = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4};
	VkDescriptorPoolCreateInfo dpci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &psz};
	VkDescriptorPool dpool;
	OK(vkCreateDescriptorPool(dev, &dpci, NULL, &dpool));
	VkDescriptorSetAllocateInfo dai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dpool, .descriptorSetCount = 1,
	                                   .pSetLayouts = &dsl};
	OK(vkAllocateDescriptorSets(dev, &dai, &set));
	VkPushConstantRange pcr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32 * sizeof(float)};
	VkPipelineLayoutCreateInfo plci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl,
	                                   .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr};
	OK(vkCreatePipelineLayout(dev, &plci, NULL, &pl));

	border = sampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER), edged = sampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
	return true;
}

//! What the shader reads at a binding: 0 the frame's buffer (with `border`), 1 the picture under it, 2 a panel's texture, 3 the room view
static void
bind(uint32_t at, VkSampler s, VkImageView v)
{
	VkDescriptorImageInfo ii = {s, v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = at, .descriptorCount = 1,
	                          .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
	vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
}

//! Of `meshes` meshes, with the shader's specialization constants 0 to 7 as the bits of `consts`
static VkPipeline
pipeline(VkShaderModule vs, VkShaderModule fs, uint32_t meshes, uint32_t consts)
{
	VkBool32 sv[8];
	VkSpecializationMapEntry me[8];
	for (uint32_t i = 0; i < 8; i++) {
		sv[i] = consts >> i & 1;
		me[i] = (VkSpecializationMapEntry){i, i * sizeof(VkBool32), sizeof(VkBool32)};
	}
	const VkSpecializationInfo si = {8, me, sizeof(sv), sv};
	VkPipelineShaderStageCreateInfo st[2] = {
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL},
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", &si}};
	VkVertexInputBindingDescription vb[3];
	VkVertexInputAttributeDescription va[10] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0}};
	for (uint32_t i = 0; i < meshes; i++) {
		vb[i] = (VkVertexInputBindingDescription){i, 8 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX};
	}
	for (uint32_t i = 0; i < 3 * meshes; i++) {
		va[1 + i] = (VkVertexInputAttributeDescription){1 + i, i / 3, VK_FORMAT_R32G32_SFLOAT, (uint32_t)((2 + 2 * (i % 3)) * sizeof(float))};
	}
	VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
	                                           .vertexBindingDescriptionCount = meshes, .pVertexBindingDescriptions = vb,
	                                           .vertexAttributeDescriptionCount = 1 + 3 * meshes, .pVertexAttributeDescriptions = va};
	VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
	                                             .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
	VkViewport vp = {0, 0, W, H, 0, 1};
	VkRect2D sc = {{0, 0}, {W, H}};
	VkPipelineViewportStateCreateInfo vps = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1,
	                                         .pViewports = &vp, .scissorCount = 1, .pScissors = &sc};
	VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
	VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
	                                           .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
	VkPipelineColorBlendAttachmentState cba = {.colorWriteMask = 0xf};
	VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1,
	                                          .pAttachments = &cba};
	VkGraphicsPipelineCreateInfo gpci = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st,
	                                     .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps,
	                                     .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = pl,
	                                     .renderPass = rp};
	VkPipeline p;
	OK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, NULL, &p));
	return p;
}

//! A run of the indices drawn with a pipeline
struct run
{
	VkPipeline pipe;
	uint32_t from, n;
};

//! The panel's picture into `out`: `clear` where nothing is drawn. verts and idx hold the meshes and the cells, pc the push constants
static void
draw(const struct run *r, int n, const float pc[32], float clear)
{
	begin();
	VkClearValue cv = {.color = {.float32 = {clear, clear, clear, 1}}};
	VkRenderPassBeginInfo rbi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb,
	                             .renderArea = {{0, 0}, {W, H}}, .clearValueCount = 1, .pClearValues = &cv};
	vkCmdBeginRenderPass(cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &set, 0, NULL);
	vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32 * sizeof(float), pc);
	const VkBuffer bufs[3] = {vbuf, vbuf, vbuf};
	const VkDeviceSize offs[3] = {0, NV * 8 * sizeof(float), 2 * NV * 8 * sizeof(float)};
	vkCmdBindVertexBuffers(cmd, 0, 3, bufs, offs);
	vkCmdBindIndexBuffer(cmd, ibuf, 0, VK_INDEX_TYPE_UINT16);
	for (int i = 0; i < n; i++) {
		vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r[i].pipe);
		vkCmdDrawIndexed(cmd, r[i].n, 1, r[i].from, 0, 0);
	}
	vkCmdEndRenderPass(cmd);
	VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {W, H, 1}};
	vkCmdCopyImageToBuffer(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &c);
	submit();
}

//! All the grid's cells, six indices each, as warp_cull writes them
static void
all_cells(uint16_t *list)
{
	for (int j = 0, k = 0; j < GRID; j++) {
		for (int i = 0; i < GRID; i++, k += 6) {
			const uint16_t c = (uint16_t)(j * (GRID + 1) + i), q[6] = {c, c + 1, c + GRID + 1, c + 1, c + GRID + 2, c + GRID + 1};
			memcpy(list + k, q, sizeof(q));
		}
	}
}

//! The six texture coordinates that a mesh gives the pixel (x, y), as the two triangles of its cell interpolate them
static void
at_pixel(const float *m, int x, int y, float uv[6])
{
	const int cw = W / GRID, ch = H / GRID, i = x / cw, j = y / ch;
	const float fx = ((float)(x % cw) + 0.5f) / (float)cw, fy = ((float)(y % ch) + 0.5f) / (float)ch;
	const float *a = m + 8 * (j * (GRID + 1) + i), *b = a + 8, *c = a + 8 * (GRID + 1), *d = c + 8;
	for (int k = 0; k < 6; k++) {
		uv[k] = fx + fy < 1 ? a[2 + k] + fx * (b[2 + k] - a[2 + k]) + fy * (c[2 + k] - a[2 + k])
		                    : d[2 + k] + (1 - fx) * (c[2 + k] - d[2 + k]) + (1 - fy) * (b[2 + k] - d[2 + k]);
	}
}
