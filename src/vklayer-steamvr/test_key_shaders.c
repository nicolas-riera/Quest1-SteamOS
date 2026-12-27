// The PC's key taken out as its picture is copied (nv12_key.frag) and the rest composed by Monado's warp (quest1_compose_spv.h, BAKED),
// against the same composition worked out here step by step, and the warp that takes the key out itself (KEYED, the room view in the frame): the
// same to a few levels of the 8 bits the copy keeps. Under overlays of any opacity, the room view apart and not, with colour work and
// without, an empty frame and not. A picture without any of the key is copied bit for bit.
// Runs on any Vulkan device (Mesa's software one will do); without one it says so and passes.
// Build: gcc -std=gnu11 -O2 test_key_shaders.c -o test_key_shaders -lm -ldl
#include <stdio.h>
#if !defined(__linux__) || !__has_include(<vulkan/vulkan.h>)
int main(void)
{
	printf("no Vulkan headers here: skipped\n");
	return 0;
}
#else
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../monado/src/xrt/compositor/main/quest1_compose_spv.h"
#include "quest1_nv12_spv.h"
#include "quest1_veil.h"

#define W 256
#define H 128
#define FUNCS(X)                                                                                                       \
	X(GetPhysicalDeviceMemoryProperties) X(GetDeviceQueue) X(CreateImage) X(CreateImageView) X(CreateBuffer)       \
	X(GetImageMemoryRequirements) X(GetBufferMemoryRequirements) X(AllocateMemory) X(BindImageMemory)              \
	X(BindBufferMemory) X(MapMemory) X(CreateSampler) X(CreateDescriptorSetLayout) X(CreateDescriptorPool)         \
	X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreatePipelineLayout) X(CreateRenderPass)                  \
	X(CreateFramebuffer) X(CreateShaderModule) X(CreateGraphicsPipelines) X(CreateCommandPool)                     \
	X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) X(CmdPipelineBarrier)                      \
	X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdBindPipeline)   \
	X(CmdBindDescriptorSets) X(CmdBindVertexBuffers) X(CmdPushConstants) X(CmdDraw) X(QueueSubmit) X(QueueWaitIdle)
#define X(n) static PFN_vk##n vk##n;
FUNCS(X)
#undef X

static VkDevice dev;
static VkQueue queue;
static VkCommandBuffer cmd;
static VkPhysicalDeviceMemoryProperties mem_props;
static VkRenderPass rp;
static VkBuffer rb;
static uint8_t *back;

#define OK(e)                                                                                                          \
	do {                                                                                                           \
		VkResult r_ = (e);                                                                                     \
		if (r_ != VK_SUCCESS) {                                                                                \
			fprintf(stderr, "%s:%d: %s: %d\n", __FILE__, __LINE__, #e, r_);                                \
			exit(1);                                                                                       \
		}                                                                                                      \
	} while (0)

static VkDeviceMemory memory(VkMemoryRequirements mr, VkMemoryPropertyFlags want)
{
	uint32_t t = 0;
	while (t < mem_props.memoryTypeCount && (!(mr.memoryTypeBits & (1u << t)) || (mem_props.memoryTypes[t].propertyFlags & want) != want))
		t++;
	const VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, t};
	VkDeviceMemory m;
	OK(vkAllocateMemory(dev, &ai, NULL, &m));
	return m;
}

static VkBuffer buffer(VkDeviceSize size, VkBufferUsageFlags usage, void **map)
{
	const VkBufferCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
	VkBuffer b;
	VkMemoryRequirements mr;
	OK(vkCreateBuffer(dev, &ci, NULL, &b));
	vkGetBufferMemoryRequirements(dev, b, &mr);
	VkDeviceMemory m = memory(mr, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	OK(vkBindBufferMemory(dev, b, m, 0));
	OK(vkMapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, map));
	return b;
}

struct pic
{
	VkImage img;
	VkImageView view;
	VkFramebuffer fb;
};

static struct pic image(uint32_t w, uint32_t h)
{
	struct pic p;
	const VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
	                              .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
	                              .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
	                                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT};
	OK(vkCreateImage(dev, &ci, NULL, &p.img));
	VkMemoryRequirements mr;
	vkGetImageMemoryRequirements(dev, p.img, &mr);
	OK(vkBindImageMemory(dev, p.img, memory(mr, 0), 0));
	const VkImageViewCreateInfo vc = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = p.img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
	                                  .format = VK_FORMAT_R8G8B8A8_UNORM, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	OK(vkCreateImageView(dev, &vc, NULL, &p.view));
	const VkFramebufferCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 1,
	                                    .pAttachments = &p.view, .width = w, .height = h, .layers = 1};
	OK(vkCreateFramebuffer(dev, &fc, NULL, &p.fb));
	return p;
}

static void begin(void)
{
	const VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	OK(vkBeginCommandBuffer(cmd, &bi));
}

static void submit(void)
{
	OK(vkEndCommandBuffer(cmd));
	const VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
	OK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
	OK(vkQueueWaitIdle(queue));
}

static void barrier(VkImage img, VkImageLayout from)
{
	const VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
	                                .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, .oldLayout = from,
	                                .newLayout = VK_IMAGE_LAYOUT_GENERAL, .image = img,
	                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

static int rnd(int n) { return rand() % n; }

//! What the picture kind of thing is: 0 the PC's (its key in patches, its edges, plain colours), 1 overlays (premultiplied), 2 the cameras
static struct pic source(int kind, uint8_t *keep)
{
	uint8_t *p;
	VkBuffer b = buffer(W * H * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, (void **)&p);
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			uint8_t *c = p + 4 * (y * W + x);
			const int patch = (x / 16 + y / 16) % 4;
			int v[4] = {rnd(256), rnd(256), rnd(256), 255};
			if (kind == 0 && patch < 3) { // the key itself, the key mixed with something, gray
				const float k = patch == 0 ? 1.0f : patch == 1 ? (float)rnd(1000) / 999 : 0.0f;
				const int g = patch == 1 ? rnd(256) : 128;
				v[0] = v[2] = (int)lroundf((float)g * (1 - k)), v[1] = (int)lroundf((float)g * (1 - k) + 255 * k);
			} else if (kind == 1) {
				v[3] = patch == 0 ? 0 : patch == 1 ? 255 : rnd(256);
				for (int i = 0; i < 3; i++)
					v[i] = v[i] * v[3] / 255;
			}
			for (int i = 0; i < 4; i++)
				c[i] = (uint8_t)v[i];
		}
	memcpy(keep, p, W * H * 4);
	struct pic t = image(W, H);
	begin();
	barrier(t.img, VK_IMAGE_LAYOUT_UNDEFINED);
	const VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {W, H, 1}};
	vkCmdCopyBufferToImage(cmd, b, t.img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
	barrier(t.img, VK_IMAGE_LAYOUT_GENERAL);
	submit();
	return t;
}

static float dec(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static float enc(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1 / 2.4f) - 0.055f; }
static float clamp01(float c) { return fminf(fmaxf(c, 0), 1); }

//! What a pixel is: the PC's picture p without its key (green), over the room rm (apart) or with it in the overlays' colour, under the overlays o
static void meant(const uint8_t p[4], const uint8_t o[4], const float rm[3], bool apart, float least, const float *work, float out[3])
{
	const float k = clamp01(dec(p[1] / 255.0f) - dec((p[0] > p[2] ? p[0] : p[2]) / 255.0f)), oa = o[3] / 255.0f;
	float a = 1 - clamp01((k - 0.12f) / (0.6f - 0.12f));
	a += least * (1 - a);
	for (int i = 0; i < 3; i++) {
		const float l = fminf(fmaxf(dec(p[i] / 255.0f) - (i == 1 ? 1 - a : 0), 0), a), ov = dec(o[i] / 255.0f);
		const float r = apart ? (l + dec(rm[i]) * (1 - a)) * (1 - oa) + ov : l * (1 - oa) + ov * (1 - (1 - oa) * a);
		out[i] = 255 * clamp01(fmaxf(enc(r * work[i]) * work[4 + i], work[7]));
	}
}

static VkShaderModule module(const uint32_t *code, size_t size)
{
	const VkShaderModuleCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = code};
	VkShaderModule m;
	OK(vkCreateShaderModule(dev, &ci, NULL, &m));
	return m;
}

static VkPipeline pipeline(VkShaderModule vs, VkShaderModule fs, const VkSpecializationInfo *si, VkPipelineLayout pl, bool mesh)
{
	const VkPipelineShaderStageCreateInfo st[2] = {
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL},
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", si}};
	VkVertexInputBindingDescription vb[3];
	VkVertexInputAttributeDescription va[10] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0}};
	for (uint32_t i = 0; i < 3; i++)
		vb[i] = (VkVertexInputBindingDescription){i, 8 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX};
	for (uint32_t i = 0; i < 9; i++)
		va[1 + i] = (VkVertexInputAttributeDescription){1 + i, i / 3, VK_FORMAT_R32G32_SFLOAT, (uint32_t)((2 + 2 * (i % 3)) * sizeof(float))};
	const VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
	                                                 .vertexBindingDescriptionCount = mesh ? 3 : 0, .pVertexBindingDescriptions = vb,
	                                                 .vertexAttributeDescriptionCount = mesh ? 10 : 0, .pVertexAttributeDescriptions = va};
	const VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
	                                                   .topology = mesh ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
	const VkViewport vp = {0, 0, W, H, 0, 1};
	const VkRect2D sc = {{0, 0}, {W, H}};
	const VkPipelineViewportStateCreateInfo vps = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1,
	                                               .pViewports = &vp, .scissorCount = 1, .pScissors = &sc};
	const VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
	const VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
	                                                 .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
	const VkPipelineColorBlendAttachmentState ba = {.colorWriteMask = 0xf};
	const VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1,
	                                                .pAttachments = &ba};
	const VkGraphicsPipelineCreateInfo gp = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st,
	                                         .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps,
	                                         .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .layout = pl,
	                                         .renderPass = rp};
	VkPipeline p;
	OK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gp, NULL, &p));
	return p;
}

static void draw(const struct pic *to, VkPipeline p, VkPipelineLayout pl, VkDescriptorSet set, const void *push, uint32_t size, VkBuffer mesh, uint8_t *out)
{
	begin();
	const VkRenderPassBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = to->fb,
	                                  .renderArea = {{0, 0}, {W, H}}};
	vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &set, 0, NULL);
	vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, size, push);
	if (mesh) {
		const VkBuffer b[3] = {mesh, mesh, mesh};
		const VkDeviceSize o[3] = {0, 0, 0};
		vkCmdBindVertexBuffers(cmd, 0, 3, b, o);
	}
	vkCmdDraw(cmd, mesh ? 4 : 3, 1, 0, 0);
	vkCmdEndRenderPass(cmd);
	barrier(to->img, VK_IMAGE_LAYOUT_GENERAL);
	const VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {W, H, 1}};
	vkCmdCopyImageToBuffer(cmd, to->img, VK_IMAGE_LAYOUT_GENERAL, rb, 1, &c);
	submit();
	memcpy(out, back, W * H * 4);
}

int main(void)
{
	void *lib = dlopen("libvulkan.so.1", RTLD_NOW);
	PFN_vkGetInstanceProcAddr gipa = lib ? (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr") : NULL;
	PFN_vkCreateInstance create = gipa ? (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance") : NULL;
	const VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0};
	const VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
	VkInstance inst;
	VkPhysicalDevice phys;
	uint32_t n = 1;
	const float prio = 1;
	const VkDeviceQueueCreateInfo qci = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio};
	const VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci};
	if (!create || create(&ici, NULL, &inst) != VK_SUCCESS ||
	    ((PFN_vkEnumeratePhysicalDevices)gipa(inst, "vkEnumeratePhysicalDevices"))(inst, &n, &phys) < 0 || n == 0 ||
	    ((PFN_vkCreateDevice)gipa(inst, "vkCreateDevice"))(phys, &dci, NULL, &dev) != VK_SUCCESS) {
		printf("no Vulkan device: skipped\n");
		return 0;
	}
#define X(f) vk##f = (PFN_vk##f)gipa(inst, "vk" #f);
	FUNCS(X)
#undef X
	vkGetPhysicalDeviceMemoryProperties(phys, &mem_props);
	vkGetDeviceQueue(dev, 0, 0, &queue);
	const VkCommandPoolCreateInfo pci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
	VkCommandPool pool;
	OK(vkCreateCommandPool(dev, &pci, NULL, &pool));
	const VkCommandBufferAllocateInfo cai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 1};
	OK(vkAllocateCommandBuffers(dev, &cai, &cmd));
	const VkAttachmentDescription att = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
	                                     .finalLayout = VK_IMAGE_LAYOUT_GENERAL};
	const VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	const VkSubpassDescription sub = {.colorAttachmentCount = 1, .pColorAttachments = &ref};
	const VkRenderPassCreateInfo rci = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &att,
	                                    .subpassCount = 1, .pSubpasses = &sub};
	OK(vkCreateRenderPass(dev, &rci, NULL, &rp));
	rb = buffer(W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, (void **)&back);
	float *v;
	VkBuffer mesh = buffer(4 * 8 * sizeof(float), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, (void **)&v);
	for (int i = 0; i < 4; i++) { // the three channels at the same place, texel on pixel
		const float x = (float)(i & 1), y = (float)(i >> 1);
		v[8 * i] = 2 * x - 1, v[8 * i + 1] = 2 * y - 1;
		for (int k = 0; k < 3; k++)
			v[8 * i + 2 + 2 * k] = x, v[8 * i + 3 + 2 * k] = y;
	}
	srand(1224);
	static uint8_t is[W * H * 4], src[W * H * 4], lay[W * H * 4], cam[W * H * 4], cut[W * H * 4];
	struct pic pc = source(0, src), over = source(1, lay), cams = source(2, cam), copy = image(W, H), out = image(W, H);
	const VkSamplerCreateInfo sci = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
	                                 .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
	                                 .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
	VkSampler smp;
	OK(vkCreateSampler(dev, &sci, NULL, &smp));
	VkDescriptorSetLayoutBinding b[4];
	for (uint32_t i = 0; i < 4; i++)
		b[i] = (VkDescriptorSetLayoutBinding){i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL};
	const VkDescriptorSetLayoutCreateInfo dci2 = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 4, .pBindings = b};
	VkDescriptorSetLayout dsl;
	OK(vkCreateDescriptorSetLayout(dev, &dci2, NULL, &dsl));
	const VkDescriptorPoolSize psz = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 12};
	const VkDescriptorPoolCreateInfo dpc = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 3, .poolSizeCount = 1, .pPoolSizes = &psz};
	VkDescriptorPool dpool;
	OK(vkCreateDescriptorPool(dev, &dpc, NULL, &dpool));
	// the copy's (the picture first), the warp's over the picture, the warp's over the copy
	const VkImageView views[3][4] = {{pc.view, pc.view, pc.view, pc.view}, {over.view, pc.view, over.view, cams.view}, {over.view, copy.view, over.view, cams.view}};
	VkDescriptorSet set[3];
	begin();
	barrier(copy.img, VK_IMAGE_LAYOUT_UNDEFINED);
	submit();
	for (int i = 0; i < 3; i++) {
		const VkDescriptorSetAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dpool, .descriptorSetCount = 1,
		                                        .pSetLayouts = &dsl};
		OK(vkAllocateDescriptorSets(dev, &ai, &set[i]));
		for (uint32_t k = 0; k < 4; k++) {
			const VkDescriptorImageInfo ii = {smp, views[i][k], VK_IMAGE_LAYOUT_GENERAL};
			const VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set[i], .dstBinding = k, .descriptorCount = 1,
			                                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii};
			vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
		}
	}
	const VkPushConstantRange pcr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 28 * sizeof(float)};
	const VkPipelineLayoutCreateInfo plc = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &dsl,
	                                        .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr};
	VkPipelineLayout pl;
	OK(vkCreatePipelineLayout(dev, &plc, NULL, &pl));
	const VkPipeline bake = pipeline(module(nv12_copy_vert, sizeof(nv12_copy_vert)), module(nv12_key_frag, sizeof(nv12_key_frag)), NULL, pl, false);
	const VkShaderModule vs = module(q1_compose_vert_spv, sizeof(q1_compose_vert_spv)), fs = module(q1_compose_frag_spv, sizeof(q1_compose_frag_spv));
	int fails = 0, run = 0;
	// by EMPTY, INNER, the room apart (none, this eye's in the left half, the right), colour work, a floor of the opacity
	for (int k = 0; k < 2 * 2 * 3 * 2 * 2; k++) {
		const bool empty = k & 1, inner = k & 2, work = k & 4;
		const float least = k & 8 ? 0.25f : 0.0f;
		const int room = k / 16;
		const float bk[12] = {0.12f, 0.6f, least, 1, 0, 1, 0, 0, 1, 0, 1, 0};
		draw(&copy, bake, pl, set[0], bk, sizeof(bk), VK_NULL_HANDLE, cut);
		float push[28] = {0.5f, 0.5f, 0.5f, 0.5f, 0, 0, 0, 0, 0, 0, 0, 0, 0.12f, 0.6f, least, (float)(2 + (room ? 4 << room : 0)),
		                  1, 1, 1, 2, 1, 1, 1, 0, W, H, 0, 0};
		float cw[8] = {1, 1, 1, 0, 1, 1, 1, 0};
		if (work)
			memcpy(cw, (float[8]){0.8f, 0.7f, 0.9f, 1, 0.95f, 1, 0.9f, 0.02f}, sizeof(cw)), memcpy(push + 16, cw, sizeof(cw));
		for (int baked = room != 0; baked < (room && !work ? 3 : 2); baked++) { // 2: the short way (PLAIN)
			const VkBool32 sv[8] = {VK_TRUE, VK_FALSE, empty, inner, VK_FALSE, baked > 0, VK_FALSE, baked == 2};
			VkSpecializationMapEntry me[8];
			for (uint32_t i = 0; i < 8; i++)
				me[i] = (VkSpecializationMapEntry){i, i * sizeof(VkBool32), sizeof(VkBool32)};
			const VkSpecializationInfo si = {8, me, sizeof(sv), sv};
			draw(&out, pipeline(vs, fs, &si, pl, true), pl, set[1 + (baked > 0)], push, sizeof(push), mesh, is);
			int worst = 0, at = 0, far = 0;
			float w[3], ww[3] = {0};
			for (int i = 0; i < W * H; i++) {
				static const uint8_t nothing[4];
				float rm[3] = {0};
				const float x = (float)(room == 2) * W / 2 + 0.5f * ((float)(i % W) + 0.5f), lo = room == 2 ? W / 2 + 0.5f : 0.5f, hi = lo + W / 2 - 1;
				const float at_x = fminf(fmaxf(x, lo), hi) - 0.5f;
				const int x0 = (int)at_x, x1 = x0 + 1 < W ? x0 + 1 : x0;
				for (int j = 0; j < 3 && room; j++) {
					const float f = at_x - (float)x0;
					rm[j] = ((1 - f) * cam[4 * (i / W * W + x0) + j] + f * cam[4 * (i / W * W + x1) + j]) / 255;
				}
				meant(src + 4 * i, empty ? nothing : lay + 4 * i, rm, room != 0, least, cw, w);
				for (int j = 0; j < 3; j++) {
					const int d = abs((int)lroundf(w[j]) - is[4 * i + j]);
					far += d > 3;
					if (d > worst)
						worst = d, at = i, memcpy(ww, w, sizeof(w));
				}
			}
			run++;
			// (a dark part of the picture that is nearly gone is kept in few levels: seldom, and small)
			if (worst > 9 || far > W * H / 200) {
				fails++;
				fprintf(stderr, "baked %d, empty %d, inner %d, colour work %d, floor %.2f, room %d: %d values more than 3 off, by %d at most, at %d %d: "
				        "%d/%d/%d, not %.0f/%.0f/%.0f (the PC's %d/%d/%d, the copy %d/%d/%d/%d)\n",
				        baked, empty, inner, work, least, room, far, worst, at % W, at / W, is[4 * at], is[4 * at + 1], is[4 * at + 2], ww[0], ww[1], ww[2],
				        src[4 * at], src[4 * at + 1], src[4 * at + 2], cut[4 * at], cut[4 * at + 1], cut[4 * at + 2], cut[4 * at + 3]);
			}
		}
		for (int i = 0; i < W * H; i++) // no more green than anything else: not touched
			if (src[4 * i + 1] <= (src[4 * i] > src[4 * i + 2] ? src[4 * i] : src[4 * i + 2]) && (memcmp(&src[4 * i], &cut[4 * i], 3) || cut[4 * i + 3] != 255)) {
				fprintf(stderr, "a colour without the key was changed at %d %d\n", i % W, i / W);
				return 1;
			}
	}
	// behind SteamVR's menu: both copies darker by its veil, and as much of the picture left
	static struct q1_veil veil;
	q1_veil_asked(&veil, 0.58f, 1);
	const struct q1_veil_by by = q1_veil_by(&veil, 1);
	const float dark[12] = {0.12f, 0.6f, 0, 1, 0, 1, 0, 0, by.gain, by.off, by.least, 0}, light[12] = {0.12f, 0.6f, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0};
	const VkPipeline plain = pipeline(module(nv12_copy_vert, sizeof(nv12_copy_vert)), module(nv12_veil_frag, sizeof(nv12_veil_frag)), NULL, pl, false);
	for (int keyed = 0; keyed < 2; keyed++) {
		static uint8_t was[W * H * 4];
		draw(&copy, keyed ? bake : plain, pl, set[0], light, sizeof(light), VK_NULL_HANDLE, was);
		draw(&copy, keyed ? bake : plain, pl, set[0], dark, sizeof(dark), VK_NULL_HANDLE, cut);
		int off = 0;
		for (int i = 0; i < W * H; i++) {
			for (int j = 0; j < 3; j++) {
				const float c = was[4 * i + j] / 255.0f, a = was[4 * i + 3] / 255.0f;
				off += fabsf(cut[4 * i + j] - 255 * fmaxf(c * by.gain - by.off * a, c * by.least)) > 1.6f;
			}
			off += cut[4 * i + 3] != was[4 * i + 3];
			if (!keyed)
				off += memcmp(&was[4 * i], &src[4 * i], 3) != 0;
		}
		printf("%s picture behind the menu: %d values off\n", keyed ? "a keyed" : "a", off);
		fails += off != 0;
	}
	printf("the key taken out at the copy: %d of %d as meant\n", run - fails, run);
	return fails != 0;
}
#endif
