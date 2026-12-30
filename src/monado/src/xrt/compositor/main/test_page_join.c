// Copyright 2026, Quest1-SteamOS contributors
// SPDX-License-Identifier: BSL-1.0
// test_page_join.c: a panel left out of the frame (quest1_page.h) shows no line where its edge, drawn into the frame, ends and its inside, read
// from its own texture, begins; with the head where the frame was drawn for, and turned away from there by up to 3 degrees. The whole way that a
// warp goes: the panel by its draw, the frame's buffer with the hole that the layer leaves, the bent and turned grid, its cells' lists
// (quest1_warp_soa.h, q1_page_split) and the committed shader, on any Vulkan device (Mesa's software one will do; without one it says so and
// passes). A flat gray panel has to come out as one gray.
// Build: gcc -std=gnu11 -O2 test_page_join.c -o test_page_join -lm -ldl
#include <stdio.h>
#if !defined(__linux__) || !__has_include(<vulkan/vulkan.h>)
int
main(void)
{
	printf("no Vulkan headers here: skipped\n");
	return 0;
}
#else
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "quest1_compose_spv.h"
#include "quest1_page_spv.h"
#include "quest1_warp_soa.h"

#define W 1440 // a panel
#define H 1600
#define EW 1216 // an eye's buffer
#define EH 1344
#define GRID 40
#define NV ((GRID + 1) * (GRID + 1))
#define GRAY 150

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

// the eye's view, tangents: left, right, up, down (half 0 is the right eye)
static const float TL = -0.9004f, TR = 1.2799f, TU = 1.0724f, TD = -1.3270f;

#ifdef Q1_REAL_MESH
#include Q1_REAL_MESH // warp_build_mesh itself: mesh(yaw, pitch, roll, out)
#else
//! A panel's grid through a lens much like the headset's, its three colours apart, the head turned by so many degrees since the frame
static void
mesh(float yaw, float pitch, float roll, float *out)
{
	const float k = 3.14159265f / 180, cy = cosf(yaw * k), sy = sinf(yaw * k), cp = cosf(pitch * k), sp = sinf(pitch * k);
	const float cr = cosf(roll * k), sr = sinf(roll * k);
	const float m[9] = {cy * cr + sy * sp * sr, -cy * sr + sy * sp * cr, sy * cp, cp * sr, cp * cr, -sp,
	                    -sy * cr + cy * sp * sr, sy * sr + cy * sp * cr, cy * cp};
	for (int j = 0; j <= GRID; j++) {
		for (int i = 0; i <= GRID; i++) {
			float *v = out + 8 * (j * (GRID + 1) + i);
			v[0] = 2.0f * (float)i / GRID - 1, v[1] = 2.0f * (float)j / GRID - 1;
			const float x = 0.763f * v[0] + 0.077f, y = -0.848f * v[1] - 0.07f, r2 = x * x + y * y, s = 1 + 0.36f * r2 + 0.35f * r2 * r2;
			for (int c = 0; c < 3; c++) {
				const float q = s * (c == 0 ? 0.996f - 0.007f * r2 : c == 1 ? 1 : 1.006f + 0.02f * r2), d[3] = {x * q, y * q, -1};
				const float e = -(m[6] * d[0] + m[7] * d[1] + m[8] * d[2]);
				v[2 + 2 * c] = ((m[0] * d[0] + m[1] * d[1] + m[2] * d[2]) / e - TL) / (TR - TL);
				v[3 + 2 * c] = (TU - (m[3] * d[0] + m[4] * d[1] + m[5] * d[2]) / e) / (TU - TD);
			}
		}
	}
}
#endif

//! Steam's page as SteamVR draws it, 1.6 m away, seen by an eye that looks so many degrees aside (`curved`: bent to a cylinder)
static bool
panel(float yaw, float pitch, float roll, bool curved, struct q1d_page_half *p)
{
	const float k = 3.14159265f / 180, cy = cosf(yaw * k), sy = sinf(yaw * k), cp = cosf(pitch * k), sp = sinf(pitch * k);
	const float cr = cosf(roll * k), sr = sinf(roll * k);
	const float view[16] = {cy * cr + sy * sp * sr, -cy * sr + sy * sp * cr, sy * cp, 0, cp * sr, cp * cr, -sp, 0,
	                        -sy * cr + cy * sp * sr, sy * sr + cy * sp * cr, cy * cp, 0, 0, 0, 0, 1};
	const float model[16] = {2, 0, 0, 0.1f, 0, 2, 0, -0.1f, 0, 0, 2, -1.6f, 0, 0, 0, 1};
	const float proj[16] = {2 / (TR - TL), 0, (TR + TL) / (TR - TL), 0, 0, 2 / (TU - TD), (TU + TD) / (TU - TD), 0, 0, 0, -1, -0.1f, 0, 0, -1, 0};
	const struct q1_page_draw d = {.model = model, .view = view, .proj = proj, .sy = 0.5625f, .sx = 1, .curved = curved, .radius = 1.2f,
	                               .span = 1 / 1.2f, .start = 0.5f / 1.2f, .ax = 0.5f, .bx = 1, .ay = 0.5f, .by = 1, .uv0 = {0, 1}, .uv1 = {1, 0}};
	return q1_page_make(&d, EW, EH, p);
}

//! The frame's buffer: the panel, but for the hole that quest1_pagecut.c leaves (qpg_hole). Nothing around it
static void
draw_frame(const struct q1d_page_half *p, uint8_t *out)
{
	const int x0 = (int)ceilf(p->rect[0] * EW) + 2, y0 = (int)ceilf(p->rect[1] * EH) + 2;
	const int x1 = (int)floorf(p->rect[2] * EW) - 2, y1 = (int)floorf(p->rect[3] * EH) - 2;
	memset(out, 0, EW * EH * 4);
	for (int y = 0; y < EH; y++) {
		for (int x = 0; x < EW; x++) {
			float uv[2];
			if (!(x >= x0 && x < x1 && y >= y0 && y < y1) && q1_page_uv(p, ((float)x + 0.5f) / EW, ((float)y + 0.5f) / EH, uv, NULL) &&
			    uv[0] > 0 && uv[0] < 1 && uv[1] > 0 && uv[1] < 1) {
				memset(out + 4 * (y * EW + x), GRAY, 3);
				out[4 * (y * EW + x) + 3] = 255;
			}
		}
	}
}

int
main(int argc, char **argv)
{
	const char *ppm = argc > 1 ? argv[1] : NULL; // (to look at: the last picture)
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
		return 0;
	}
	const float prio = 1;
	VkDeviceQueueCreateInfo qci = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
	                               .pQueuePriorities = &prio}; // (family 0 draws on every driver this runs on)
	VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci};
	if (((PFN_vkCreateDevice)gipa(inst, "vkCreateDevice"))(phys, &dci, NULL, &dev) != VK_SUCCESS) {
		printf("no Vulkan device: skipped\n");
		return 0;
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

	VkImage target, frame_img, page_img;
	VkImageView target_view = image(W, H, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &target);
	const VkImageUsageFlags read = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	VkImageView frame_view = image(EW, EH, read, &frame_img), page_view = image(16, 16, read, &page_img);
	uint8_t *out, *up;
	VkBuffer readback = buffer(W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, (void **)&out);
	VkBuffer upload = buffer(EW * EH * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, (void **)&up);
	for (int i = 0; i < 16 * 16; i++) {
		memset(up + 4 * i, GRAY, 3);
		up[4 * i + 3] = 255;
	}
	fill(page_img, upload, 16, 16);

	VkAttachmentDescription att = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
	                               .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
	VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	VkSubpassDescription sub = {.colorAttachmentCount = 1, .pColorAttachments = &ref};
	VkRenderPassCreateInfo rpci = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &att,
	                               .subpassCount = 1, .pSubpasses = &sub};
	VkRenderPass rp;
	OK(vkCreateRenderPass(dev, &rpci, NULL, &rp));
	VkFramebufferCreateInfo fbci = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1,
	                                .pAttachments = &target_view, .width = W, .height = H, .layers = 1};
	VkFramebuffer fb;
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
	VkDescriptorSet set;
	OK(vkAllocateDescriptorSets(dev, &dai, &set));
	const VkSampler border = sampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER), edged = sampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
	for (uint32_t i = 0; i < 4; i++) {
		VkDescriptorImageInfo ii = {i ? edged : border, i == 2 ? page_view : frame_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = i, .descriptorCount = 1,
		                          .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
		vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
	}
	VkPushConstantRange pcr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32 * sizeof(float)};
	VkPipelineLayoutCreateInfo plci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl,
	                                   .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr};
	VkPipelineLayout pl;
	OK(vkCreatePipelineLayout(dev, &plci, NULL, &pl));

	// the shader for the cells across the panel's rectangle (constant 1), and for those in it
	VkPipeline pipes[2];
	const VkShaderModule vs = module(q1_compose_vert_spv, sizeof(q1_compose_vert_spv)), fs = module(q1_page_frag_spv, sizeof(q1_page_frag_spv));
	for (int k = 0; k < 2; k++) {
		const VkBool32 sv = k == 0;
		const VkSpecializationMapEntry me = {1, 0, sizeof(VkBool32)};
		const VkSpecializationInfo si = {1, &me, sizeof(sv), &sv};
		VkPipelineShaderStageCreateInfo st[2] = {
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL},
		    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", &si}};
		VkVertexInputBindingDescription vb[3];
		VkVertexInputAttributeDescription va[10] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0}};
		for (uint32_t i = 0; i < 3; i++) {
			vb[i] = (VkVertexInputBindingDescription){i, 8 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX};
		}
		for (uint32_t i = 0; i < 9; i++) {
			va[1 + i] = (VkVertexInputAttributeDescription){1 + i, i / 3, VK_FORMAT_R32G32_SFLOAT, (uint32_t)((2 + 2 * (i % 3)) * sizeof(float))};
		}
		VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
		                                           .vertexBindingDescriptionCount = 3, .pVertexBindingDescriptions = vb,
		                                           .vertexAttributeDescriptionCount = 10, .pVertexAttributeDescriptions = va};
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
		OK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipes[k]));
	}
	float *v;
	uint16_t *idx;
	VkBuffer vbuf = buffer(2 * NV * 8 * sizeof(float), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, (void **)&v);
	VkBuffer ibuf = buffer(GRID * GRID * 6 * sizeof(uint16_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, (void **)&idx);

	// where the eye looks beside the panel (the frame's), then the head's turn since the frame, in degrees
	static const float looks[][3] = {{0, 0, 0}, {6, -4, 0}, {-9, 5, 2}, {14, 2, -5}};
	static const float turns[][3] = {{0, 0, 0}, {0.3f, 0, 0}, {1, 0.4f, 0}, {-2, 0.5f, 0.3f}, {3, -1.5f, 0.5f}, {0.5f, 3, 0}, {0, -1, 3}};
	int fails = 0, run = 0, worst = 255;
	for (unsigned l = 0; l < 2 * sizeof(looks) / sizeof(looks[0]); l++) {
		struct q1d_page_half p;
		if (!panel(looks[l / 2][0], looks[l / 2][1], looks[l / 2][2], l & 1, &p)) {
			fprintf(stderr, "no such panel: %u\n", l);
			return 1;
		}
		draw_frame(&p, up);
		fill(frame_img, upload, EW, EH);
		for (unsigned t = 0; t < sizeof(turns) / sizeof(turns[0]); t++) {
			static float at[NV * 8], on[NV * 8];
			static struct q1_soa a, o;
			static uint8_t mask[NV + 3];
			static uint16_t list[GRID * GRID * 6];
			mesh(turns[t][0], turns[t][1], turns[t][2], at);
			// as warp_half
			q1_soa_from(&a, at, NV);
			q1_soa_page_mask(&a, p.rect, EW, EH, mask, NV);
			q1_soa_page(&p, &a, &o, 0, NV);
			q1_soa_to(&o, at, on, 0, NV);
			for (int j = 0, k = 0; j < GRID; j++) {
				for (int i = 0; i < GRID; i++, k += 6) {
					const uint16_t c = (uint16_t)(j * (GRID + 1) + i), q[6] = {c, c + 1, c + GRID + 1, c + 1, c + GRID + 2, c + GRID + 1};
					memcpy(list + k, q, sizeof(q));
				}
			}
			uint32_t edge, in;
			const uint32_t none = q1_page_split(mask, list, GRID * GRID * 6, &edge, &in);
			memcpy(idx, list, sizeof(list));
			memcpy(v, at, sizeof(at));
			memcpy(v + 8 * NV, on, sizeof(on));

			// warp_draw_page, nothing under the panel
			float pc[32] = {[19] = 2, [16] = 1, [17] = 1, [18] = 1, [20] = 1, [21] = 1, [22] = 1};
			memcpy(pc + 28, p.rect, sizeof(p.rect));
			begin();
			VkClearValue clear = {.color = {.float32 = {1, 1, 1, 1}}};
			VkRenderPassBeginInfo rbi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb,
			                             .renderArea = {{0, 0}, {W, H}}, .clearValueCount = 1, .pClearValues = &clear};
			vkCmdBeginRenderPass(cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
			vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &set, 0, NULL);
			vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), pc);
			const VkBuffer bufs[3] = {vbuf, vbuf, vbuf};
			const VkDeviceSize offs[3] = {0, 0, sizeof(at)};
			vkCmdBindVertexBuffers(cmd, 0, 3, bufs, offs);
			vkCmdBindIndexBuffer(cmd, ibuf, 0, VK_INDEX_TYPE_UINT16);
			vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes[0]);
			vkCmdDrawIndexed(cmd, edge, 1, none, 0, 0);
			vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes[1]);
			vkCmdDrawIndexed(cmd, in, 1, none + edge, 0, 0);
			vkCmdEndRenderPass(cmd);
			VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {W, H, 1}};
			vkCmdCopyImageToBuffer(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &c);
			submit();

			// each pixel of those cells whose three places are on the panel, a little inside of its own edges
			int darkest = 255, brightest = 0, bad = 0, in_bad = 0, looked = 0;
			for (uint32_t k = none; k < GRID * GRID * 6; k += 6) {
				const int cx = list[k] % (GRID + 1) * (W / GRID), cy = list[k] / (GRID + 1) * (H / GRID);
				for (int y = cy; y < cy + H / GRID; y++) {
					for (int x = cx; x < cx + W / GRID; x++) {
						const float fx = ((float)(x - cx) + 0.5f) / (W / GRID), fy = ((float)(y - cy) + 0.5f) / (H / GRID);
						const bool first = fx + fy < 1;
						const float w[3] = {first ? 1 - fx - fy : 1 - fy, first ? fx : fx + fy - 1, first ? fy : 1 - fx};
						const float *q[3] = {on + 8 * list[k + (first ? 0 : 3)], on + 8 * list[k + (first ? 1 : 4)], on + 8 * list[k + (first ? 2 : 5)]};
						const float *e[3] = {at + 8 * list[k + (first ? 0 : 3)], at + 8 * list[k + (first ? 1 : 4)], at + 8 * list[k + (first ? 2 : 5)]};
						bool on_it = true;
						for (int ch = 2; ch < 8; ch++) {
							const float at_ch = w[0] * q[0][ch] + w[1] * q[1][ch] + w[2] * q[2][ch];
							const float in_eye = w[0] * e[0][ch] + w[1] * e[1][ch] + w[2] * e[2][ch]; // (black beyond the eye's buffer)
							on_it &= at_ch > 0.004f && at_ch < 0.996f && in_eye > 0.002f && in_eye < 0.998f;
						}
						if (!on_it) {
							continue;
						}
						looked++;
						for (int ch = 0; ch < 3; ch++) {
							const int g = out[4 * (y * W + x) + ch];
							darkest = g < darkest ? g : darkest, brightest = g > brightest ? g : brightest;
							if (abs(g - GRAY) > 2) {
								bad++, in_bad += k >= none + edge;
							}
						}
					}
				}
			}
			run++;
			worst = darkest < worst ? darkest : worst;
			if (bad || looked < 100000 || argc > 2) {
				fails += bad || looked < 100000;
				fprintf(stderr, "%s panel seen %.0f %.0f %.0f degrees aside, the head turned by %.1f %.1f %.1f: %d to %d for %d, %d values (%d in cells inside of the rectangle; %u across, %u inside)\n",
				        l & 1 ? "bent" : "flat", (double)looks[l / 2][0], (double)looks[l / 2][1], (double)looks[l / 2][2], (double)turns[t][0],
				        (double)turns[t][1], (double)turns[t][2], darkest, brightest, GRAY, bad, in_bad, edge / 6, in / 6);
				if (ppm && bad) {
					FILE *f = fopen(ppm, "wb");
					fprintf(f, "P6\n%d %d\n255\n", W, H);
					for (int i = 0; i < W * H; i++) {
						fwrite(out + 4 * i, 1, 3, f);
					}
					fclose(f);
					ppm = NULL;
				}
			}
		}
	}
	if (fails) {
		fprintf(stderr, "page join: a line in %d of %d pictures, down to %d for %d\n", fails, run, worst, GRAY);
		return 1;
	}
	printf("page join: %d pictures, one gray\n", run);
	return 0;
}
#endif
