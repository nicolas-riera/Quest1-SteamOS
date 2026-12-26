// The warp's committed shaders (quest1_warp_spv.h, quest1_compose_spv.h) run on a gray ramp, every variant Monado makes:
// without the lift the ramp comes out as it went in; with it, as quest1_black_lift.h's function says; beyond the
// render the panel stays black either way. And quest1_page_spv.h's, where the frame's own part of a panel ends and the panel's
// texture goes on: one even gray, no line between them. Runs on any Vulkan device (Mesa's software one will do); without one it
// says so and passes.
// Build: gcc -std=gnu11 -O2 test_lift_shaders.c -o test_lift_shaders -lm -ldl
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

#include "quest1_black_lift.h"
#include "quest1_compose_spv.h"
#include "quest1_page_spv.h"
#include "quest1_warp_spv.h"

// the ramp: 256 texels; the target reads it from 64 texels before its first to 64 after its last, texel by texel
#define W 384
#define H 4
#define EDGE 64
// the join: a gray panel, of which the frame has nothing from HOLE0 to HOLE1
#define JOIN 4
#define GRAY 150
#define HOLE0 100
#define HOLE1 156

#define FUNCS(X)                                                                                                       \
	X(GetPhysicalDeviceMemoryProperties) X(GetDeviceQueue) X(CreateImage) X(CreateImageView) X(CreateBuffer)           \
	X(GetImageMemoryRequirements) X(GetBufferMemoryRequirements) X(AllocateMemory) X(BindImageMemory)                  \
	X(BindBufferMemory) X(MapMemory) X(CreateSampler) X(CreateDescriptorSetLayout) X(CreateDescriptorPool)             \
	X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreatePipelineLayout) X(CreateRenderPass) X(CreateFramebuffer) \
	X(CreateShaderModule) X(CreateGraphicsPipelines) X(CreateCommandPool) X(AllocateCommandBuffers)                    \
	X(BeginCommandBuffer) X(EndCommandBuffer) X(CmdPipelineBarrier) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer)    \
	X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdBindVertexBuffers)      \
	X(CmdPushConstants) X(CmdDraw) X(QueueSubmit) X(QueueWaitIdle) X(DestroyPipeline)
#define X(n) static PFN_vk##n vk##n;
FUNCS(X)
#undef X

static VkDevice dev;
static VkQueue queue;
static VkCommandBuffer cmd;
static VkPhysicalDeviceMemoryProperties mem_props;
static int fails;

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
	VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
	                            .memoryTypeIndex = type};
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
image(uint32_t w, VkImageUsageFlags usage, VkImage *img)
{
	VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
	                        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {w, H, 1}, .mipLevels = 1, .arrayLayers = 1,
	                        .samples = VK_SAMPLE_COUNT_1_BIT, .usage = usage};
	OK(vkCreateImage(dev, &ci, NULL, img));
	VkMemoryRequirements mr;
	vkGetImageMemoryRequirements(dev, *img, &mr);
	OK(vkBindImageMemory(dev, *img, memory(mr, 0), 0));
	VkImageViewCreateInfo vci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = *img,
	                             .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
	                             .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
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
barrier(VkImage img, VkImageLayout from, VkImageLayout to)
{
	VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
	                          .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, .oldLayout = from,
	                          .newLayout = to, .image = img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1,
	                     &b);
}

//! A 256-texel source: the gray ramp, or one colour (premultiplied gray `g`, alpha `a`), with nothing from x0 to x1
static VkImageView
source(bool ramp, int g, int a, int x0, int x1)
{
	uint8_t *p;
	VkBuffer b = buffer(256 * H * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, (void **)&p);
	for (int i = 0; i < 256 * H; i++) {
		memset(p + 4 * i, ramp ? i % 256 : g, 3);
		p[4 * i + 3] = (uint8_t)a;
		if (i % 256 >= x0 && i % 256 < x1) {
			memset(p + 4 * i, 0, 4);
		}
	}
	VkImage img;
	VkImageView v = image(256, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &img);
	begin();
	barrier(img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {256, H, 1}};
	vkCmdCopyBufferToImage(cmd, b, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
	barrier(img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	submit();
	return v;
}

static VkSampler
sampler(VkSamplerAddressMode mode, VkBorderColor border)
{
	VkSamplerCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR,
	                          .minFilter = VK_FILTER_LINEAR, .addressModeU = mode, .addressModeV = mode, .addressModeW = mode,
	                          .borderColor = border};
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

int
main(void)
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
		return 0;
	}
	const float prio = 1;
	VkDeviceQueueCreateInfo qci = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
	                               .pQueuePriorities = &prio}; // (family 0 draws on every driver this runs on)
	VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
	                          .pQueueCreateInfos = &qci};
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
	VkCommandBufferAllocateInfo cbai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
	                                    .commandBufferCount = 1};
	OK(vkAllocateCommandBuffers(dev, &cbai, &cmd));

	VkImage target;
	VkImageView target_view = image(W, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &target);
	uint8_t *out;
	VkBuffer readback = buffer(W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, (void **)&out);
	VkAttachmentDescription att = {.format = VK_FORMAT_R8G8B8A8_UNORM, .samples = VK_SAMPLE_COUNT_1_BIT,
	                               .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
	VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	VkSubpassDescription sub = {.colorAttachmentCount = 1, .pColorAttachments = &ref};
	VkRenderPassCreateInfo rpci = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
	                               .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sub};
	VkRenderPass rp;
	OK(vkCreateRenderPass(dev, &rpci, NULL, &rp));
	VkFramebufferCreateInfo fbci = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp,
	                                .attachmentCount = 1, .pAttachments = &target_view, .width = W, .height = H, .layers = 1};
	VkFramebuffer fb;
	OK(vkCreateFramebuffer(dev, &fbci, NULL, &fb));

	// the mesh: a strip over the target, the three channels at the same place
	float *v;
	VkBuffer vbuf = buffer(4 * 8 * sizeof(float), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, (void **)&v);
	for (int i = 0; i < 4; i++) {
		const float x = (float)(i & 1), y = (float)(i >> 1);
		v[8 * i] = 2 * x - 1, v[8 * i + 1] = 2 * y - 1;
		for (int k = 0; k < 3; k++) {
			v[8 * i + 2 + 2 * k] = (x * W - EDGE) / 256.0f, v[8 * i + 3 + 2 * k] = y;
		}
	}

	// the same, half a texel further: each tap between two texels
	float *half;
	VkBuffer hbuf = buffer(4 * 8 * sizeof(float), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, (void **)&half);
	for (int i = 0; i < 4 * 8; i++) {
		half[i] = v[i] + (i % 8 >= 2 && i % 2 == 0 ? 0.5f / 256.0f : 0.0f);
	}

	// as warp_init: the frame's sampler has an opaque black border, the overlays' a transparent one, the picture's none
	VkSampler s_frame = sampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK);
	VkSampler s_hud = sampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK);
	VkSampler s_pic = sampler(VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK);
	VkImageView ramp = source(true, 0, 255, 0, 0), nothing = source(false, 0, 0, 0, 0), black = source(false, 0, 255, 0, 0);
	VkImageView holed = source(false, GRAY, 255, HOLE0, HOLE1), gray = source(false, GRAY, 255, 0, 0);
	VkDescriptorSetLayoutBinding b[3];
	for (uint32_t i = 0; i < 3; i++) {
		b[i] = (VkDescriptorSetLayoutBinding){i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT,
		                                      NULL};
	}
	VkDescriptorSetLayoutCreateInfo dslci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
	                                         .bindingCount = 3, .pBindings = b};
	VkDescriptorSetLayout dsl;
	OK(vkCreateDescriptorSetLayout(dev, &dslci, NULL, &dsl));
	VkDescriptorPoolSize psz = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 5 * 3};
	VkDescriptorPoolCreateInfo dpci = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 5,
	                                   .poolSizeCount = 1, .pPoolSizes = &psz};
	VkDescriptorPool dpool;
	OK(vkCreateDescriptorPool(dev, &dpci, NULL, &dpool));
	// the sets: the frame alone; under overlays that show nothing; under an opaque black one; the stream's picture under
	// a frame that shows nothing; a panel under a frame that has a part of it
	VkDescriptorSet set[5];
	const VkImageView views[5][3] = {{ramp, nothing, nothing}, {ramp, nothing, nothing}, {ramp, black, nothing},
	                                 {nothing, ramp, nothing}, {holed, nothing, gray}};
	for (int i = 0; i < 5; i++) {
		VkDescriptorSetAllocateInfo dai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dpool,
		                                   .descriptorSetCount = 1, .pSetLayouts = &dsl};
		OK(vkAllocateDescriptorSets(dev, &dai, &set[i]));
		VkDescriptorImageInfo ii[3] = {{s_frame, views[i][0], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
		                               {i == 3 ? s_pic : s_hud, views[i][1], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
		                               {s_hud, views[i][2], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
		VkWriteDescriptorSet w = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set[i], .descriptorCount = 3,
		                          .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = ii};
		w.descriptorCount = 1;
		for (uint32_t k = 0; k < 3; k++) {
			w.dstBinding = k, w.pImageInfo = &ii[k];
			vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
		}
	}
	VkPushConstantRange pcr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 32 * sizeof(float)};
	VkPipelineLayoutCreateInfo plci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
	                                   .pSetLayouts = &dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr};
	VkPipelineLayout pl;
	OK(vkCreatePipelineLayout(dev, &plci, NULL, &pl));

	const VkShaderModule mods[4][2] = {
	    {module(q1_warp_vert_spv, sizeof(q1_warp_vert_spv)), module(q1_warp_frag_spv, sizeof(q1_warp_frag_spv))},
	    {module(q1_warp_hudc_vert_spv, sizeof(q1_warp_hudc_vert_spv)),
	     module(q1_warp_hudc_frag_spv, sizeof(q1_warp_hudc_frag_spv))},
	    {module(q1_compose_vert_spv, sizeof(q1_compose_vert_spv)), module(q1_compose_frag_spv, sizeof(q1_compose_frag_spv))},
	    {module(q1_compose_vert_spv, sizeof(q1_compose_vert_spv)), module(q1_page_frag_spv, sizeof(q1_page_frag_spv))}};

	// the shaders as Monado makes them: the frame, the frame under overlays, then the stream's 16 variants (KEYED, HUD,
	// EMPTY, INNER: constants 0 to 3), then the panel's across its rectangle (constant 1)
	static const char *names[5] = {"the frame", "under overlays", "under an opaque overlay", "the stream", "the join"};
	const float lifts[3] = {0.0f, q1_black_lift(true, 100.0f), q1_black_lift(true, 20.0f)};
	int run = 0;
	for (int s = 0; s < 3 + 16 + 1; s++) {
		const int kind = s < 3 ? s : s < 3 + 16 ? 3 : JOIN, mod = kind == 0 ? 0 : kind < 3 ? 1 : kind - 1;
		const int bits = s < 3 ? 0 : kind == JOIN ? 2 : s - 3;
		for (int l = 0; l < (kind == JOIN ? 1 : 3); l++) {
			const float lift = lifts[l];
			const VkBool32 sv[5] = {bits & 1, bits >> 1 & 1, bits >> 2 & 1, bits >> 3 & 1, lift > 0};
			VkSpecializationMapEntry me[5];
			for (uint32_t i = 0; i < 5; i++) {
				me[i] = (VkSpecializationMapEntry){i, i * sizeof(VkBool32), sizeof(VkBool32)};
			}
			VkSpecializationInfo si = {5, me, sizeof(sv), sv};
			VkPipelineShaderStageCreateInfo st[2] = {
			    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, mods[mod][0], "main",
			     NULL},
			    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, mods[mod][1], "main",
			     &si}};
			VkVertexInputBindingDescription vb[3];
			VkVertexInputAttributeDescription va[10] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, 0}};
			const uint32_t meshes = mod < 2 ? (uint32_t)mod + 1 : 3;
			for (uint32_t i = 0; i < 3; i++) {
				vb[i] = (VkVertexInputBindingDescription){i, 8 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX};
			}
			for (uint32_t i = 0; i < 9; i++) {
				va[1 + i] = (VkVertexInputAttributeDescription){1 + i, i / 3, VK_FORMAT_R32G32_SFLOAT,
				                                                (uint32_t)((2 + 2 * (i % 3)) * sizeof(float))};
			}
			VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
			                                           .vertexBindingDescriptionCount = meshes, .pVertexBindingDescriptions = vb,
			                                           .vertexAttributeDescriptionCount = 1 + 3 * meshes,
			                                           .pVertexAttributeDescriptions = va};
			VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
			                                             .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP};
			VkViewport vp = {0, 0, W, H, 0, 1};
			VkRect2D sc = {{0, 0}, {W, H}};
			VkPipelineViewportStateCreateInfo vps = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
			                                         .viewportCount = 1, .pViewports = &vp, .scissorCount = 1, .pScissors = &sc};
			VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
			                                             .lineWidth = 1};
			VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
			                                           .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
			VkPipelineColorBlendAttachmentState cba = {.colorWriteMask = 0xf};
			VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
			                                          .attachmentCount = 1, .pAttachments = &cba};
			VkGraphicsPipelineCreateInfo gpci = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
			                                     .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
			                                     .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms,
			                                     .pColorBlendState = &cb, .layout = pl, .renderPass = rp};
			VkPipeline pipe;
			OK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

			// warp_compose_push: the picture's view is the whole picture, no inset, a green key (no gray is one), stored as
			// it comes; the frame's shaders take the lift alone
			const float inv = q1_black_lift_inv_knee(lift);
			const float pc[32] = {0.5f, 0.5f, 0.5f, 0.5f, 0, 0, 0, 0, 0, 0, 0, 0, 0.1f, 0.2f, 0, 2, 1, 1, 1, 2, 1, 1, 1, 0,
			                      256, H, lift, inv, (HOLE0 - 2.5f) / 256, -99, (HOLE1 + 2.5f) / 256, 99};
			const float small[2] = {lift, inv};
			begin();
			VkClearValue clear = {.color = {.float32 = {0, 0, 0, 1}}};
			VkRenderPassBeginInfo rbi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb,
			                             .renderArea = sc, .clearValueCount = 1, .pClearValues = &clear};
			vkCmdBeginRenderPass(cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);
			vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
			vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &set[kind], 0, NULL);
			vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), pc);
			if (kind < 3) {
				vkCmdPushConstants(cmd, pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(small), small);
			}
			VkBuffer m = kind == JOIN ? hbuf : vbuf, bufs[3] = {m, m, m};
			VkDeviceSize offs[3] = {0, 0, 0};
			vkCmdBindVertexBuffers(cmd, 0, 3, bufs, offs);
			vkCmdDraw(cmd, 4, 1, 0, 0);
			vkCmdEndRenderPass(cmd);
			VkBufferImageCopy c = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {W, H, 1}};
			vkCmdCopyImageToBuffer(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &c);
			submit();
			vkDestroyPipeline(dev, pipe, NULL);

			const bool inner = sv[3]; // (drawn inside the picture only)
			int bad = 0, worst = 0;
			for (int i = 0; i < W * H; i++) {
				const int x = i % W - EDGE;
				const bool in = x >= 0 && x < 256;
				if ((!in && inner) || (kind == JOIN && (x < 1 || x > 253))) {
					continue;
				}
				const float level = in && kind != 2 ? (float)x / 255.0f : 0.0f;
				const int want = kind == JOIN ? GRAY : !in ? 0 : (int)lroundf(255.0f * q1_black_lift_apply(level, lift));
				// exact, but for the rounding between two levels where the curve bends
				const int slack = kind == JOIN ? 2 : in && lift > 0 && level > 0 && level < Q1_BLACK_KNEE * lift ? 1 : 0;
				for (int k = 0; k < 3; k++) {
					const int off = abs(out[4 * i + k] - want);
					worst = off > worst ? off : worst;
					bad += off > slack;
				}
			}
			run++;
			if (bad) {
				fails++;
				fprintf(stderr, "%s, variant %d, lift %.1f: %d values wrong, by %d at most\n", names[kind], bits, 255 * lift, bad,
				        worst);
			}
		}
	}
	if (fails) {
		fprintf(stderr, "lift shaders: %d of %d failed\n", fails, run);
		return 1;
	}
	printf("lift shaders: %d shader variants checked\n", run);
	return 0;
}
#endif
