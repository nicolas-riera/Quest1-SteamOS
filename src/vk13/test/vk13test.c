// vk13test: does each part of Vulkan 1.2 and 1.3 work here, by its result (pixels, numbers), not by what is announced?
//
// On a PC it tests the vulkan13 layer over a driver cut down to the headset's (tests/test_vk13.py). On the headset it also says
// which of the extensions that Qualcomm's driver hides for this GPU work once qgl_config.txt shows them: those are the
// "probe" lines, skipped when the extension is not listed (docs/vulkan13.md, "On the headset").
//
//   vk13test [name...]     all, or the tests whose names start so. Exit code: the number of failures.
//
// No window, no sound: small images and buffers read back by the CPU, done in about a second. It loads libvulkan.so.1 itself.
#define VK_NO_PROTOTYPES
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
#include <unistd.h>

#include "vk13test_spv.h"

#define COUNT(a) (sizeof(a) / sizeof(*(a)))
#define SIZE 64

#define INSTANCE(X)                                                                                                    \
	X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties2) X(GetPhysicalDeviceFeatures2)                      \
	X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceFormatProperties2) X(EnumerateDeviceExtensionProperties)        \
	X(CreateDevice) X(GetDeviceProcAddr) X(DestroyInstance)
#define DEVICE(X)                                                                                                      \
	X(GetDeviceQueue) X(CreateBuffer) X(GetBufferMemoryRequirements) X(AllocateMemory) X(BindBufferMemory) X(MapMemory)     \
	X(CreateImage) X(GetImageMemoryRequirements) X(BindImageMemory) X(CreateImageView) X(CreateShaderModule)       \
	X(CreatePipelineLayout) X(DestroyPipelineLayout) X(CreateGraphicsPipelines) X(CreateComputePipelines)          \
	X(CreateCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) X(QueueSubmit)        \
	X(QueueWaitIdle) X(DeviceWaitIdle) X(CreateFence) X(WaitForFences) X(CreateSemaphore) X(DestroySemaphore)      \
	X(CreateDescriptorSetLayout) X(CreateDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets)         \
	X(CreateSampler) X(CreateQueryPool) X(DestroyQueryPool) X(GetQueryPoolResults) X(CmdWriteTimestamp) X(CmdResetQueryPool) X(CmdBeginQuery) X(CmdEndQuery) \
	X(CreateRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer) X(CmdBeginRenderPass) X(CmdEndRenderPass)       \
	X(CmdBindPipeline) X(CmdPushConstants) X(CmdBindDescriptorSets) X(CmdDraw) X(CmdDispatch) X(CmdSetViewport)    \
	X(CmdSetScissor) X(CmdPipelineBarrier) X(CmdCopyImageToBuffer) X(CmdExecuteCommands) X(CmdFillBuffer)          \
	X(DestroyImageView) X(DestroyDevice)                                                                           \
	X(CmdBeginRendering) X(CmdEndRendering) X(CmdPipelineBarrier2) X(QueueSubmit2) X(CmdWriteTimestamp2)           \
	X(GetSemaphoreCounterValue) X(WaitSemaphores) X(SignalSemaphore) X(ResetQueryPool) X(CmdCopyBuffer2)           \
	X(CmdCopyImage2) X(CmdBlitImage2) X(CmdCopyBufferToImage2) X(CmdCopyImageToBuffer2) X(CmdResolveImage2)        \
	X(GetDeviceBufferMemoryRequirements) X(GetDeviceImageMemoryRequirements) X(CmdSetCullMode) X(CmdSetFrontFace)  \
	X(CmdSetViewportWithCount) X(CmdSetScissorWithCount) X(CmdSetDepthTestEnable) X(CmdSetDepthWriteEnable)        \
	X(CmdSetDepthCompareOp) X(GetBufferDeviceAddress)
#define X(f) static PFN_vk##f f;
INSTANCE(X)
DEVICE(X)
#undef X

static VkInstance inst;
static VkPhysicalDevice pd;
static VkDevice dev;
static VkQueue queue;
static VkCommandPool pool;
static VkPhysicalDeviceMemoryProperties mem;
static uint32_t version;
static VkExtensionProperties exts[400];
static uint32_t next;
static int failures, passes, skips;

static VkPhysicalDeviceDescriptorIndexingFeatures indexing; //!< as the device answers

static bool has(const char *e)
{
	for (uint32_t i = 0; i < next; i++)
		if (!strcmp(exts[i].extensionName, e))
			return true;
	return false;
}
#define CHECK(c, ...)                                                                                                  \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("     %s:%d: ", __func__, __LINE__);                                                    \
			printf(__VA_ARGS__);                                                                           \
			printf("\n");                                                                                  \
			return 1;                                                                                      \
		}                                                                                                      \
	} while (0)
#define OK(call)                                                                                                       \
	do {                                                                                                           \
		VkResult r_ = (call);                                                                                  \
		CHECK(r_ == VK_SUCCESS, "%s = %d", #call, r_);                                                         \
	} while (0)
#define NEED(c) do { if (!(c)) return -1; } while (0)

// --- small helpers: a failure of these is the driver's, so they end the program ---------------------------------------------

#define MUST(call)                                                                                                     \
	do {                                                                                                           \
		VkResult r_ = (call);                                                                                  \
		if (r_ != VK_SUCCESS) {                                                                                \
			printf("FAIL set-up, line %d: %s = %d\n", __LINE__, #call, r_);                                \
			exit(99);                                                                                      \
		}                                                                                                      \
	} while (0)

static VkDeviceMemory memory(VkMemoryRequirements r, VkMemoryPropertyFlags want, bool address)
{
	VkMemoryAllocateFlagsInfo fl = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, NULL, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0};
	for (uint32_t i = 0; i < mem.memoryTypeCount; i++)
		if (r.memoryTypeBits & 1u << i && (mem.memoryTypes[i].propertyFlags & want) == want &&
		    !(mem.memoryTypes[i].propertyFlags & (VK_MEMORY_PROPERTY_PROTECTED_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT))) {
			VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, address ? &fl : NULL, r.size, i};
			VkDeviceMemory m;
			MUST(AllocateMemory(dev, &ai, NULL, &m));
			return m;
		}
	printf("FAIL set-up: no memory type\n");
	exit(99);
}
struct buf
{
	VkBuffer b;
	uint32_t *p;
};
static struct buf buffer(VkDeviceSize size, VkBufferUsageFlags usage)
{
	struct buf o;
	VkBufferCreateInfo ci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size,
	                         .usage = usage | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
	MUST(CreateBuffer(dev, &ci, NULL, &o.b));
	VkMemoryRequirements r;
	GetBufferMemoryRequirements(dev, o.b, &r);
	VkDeviceMemory m = memory(r, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
	                          usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT);
	MUST(BindBufferMemory(dev, o.b, m, 0));
	MUST(MapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, (void **)&o.p));
	memset(o.p, 0, size);
	return o;
}
struct img
{
	VkImage i;
	VkImageView v;
	VkFormat f;
};
static struct img image(VkFormat f, VkSampleCountFlagBits s, VkImageUsageFlags usage)
{
	struct img o = {.f = f};
	VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f,
	                        .extent = {SIZE, SIZE, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = s, .usage = usage};
	MUST(CreateImage(dev, &ci, NULL, &o.i));
	VkMemoryRequirements r;
	GetImageMemoryRequirements(dev, o.i, &r);
	MUST(BindImageMemory(dev, o.i, memory(r, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false), 0));
	bool depth = usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o.i, .viewType = VK_IMAGE_VIEW_TYPE_2D,
	                            .format = f, .subresourceRange = {depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	MUST(CreateImageView(dev, &vi, NULL, &o.v));
	return o;
}
#define COLOR (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)

static VkCommandBuffer commands(VkCommandBufferLevel level)
{
	VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool, level, 1};
	VkCommandBuffer cb;
	MUST(AllocateCommandBuffers(dev, &ai, &cb));
	return cb;
}
static VkCommandBuffer begin(void)
{
	VkCommandBuffer cb = commands(VK_COMMAND_BUFFER_LEVEL_PRIMARY);
	VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	MUST(BeginCommandBuffer(cb, &bi));
	return cb;
}
static void run(VkCommandBuffer cb)
{
	MUST(EndCommandBuffer(cb));
	VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
	MUST(QueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
	MUST(QueueWaitIdle(queue));
}
static void to_layout(VkCommandBuffer cb, VkImage i, VkImageAspectFlags a, VkImageLayout from, VkImageLayout to)
{
	VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT,
	                          VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, from, to, VK_QUEUE_FAMILY_IGNORED,
	                          VK_QUEUE_FAMILY_IGNORED, i, {a, 0, 1, 0, 1}};
	CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
#define TARGET VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
#define SRC VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
#define DST VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
#define CLR VK_IMAGE_ASPECT_COLOR_BIT

//! The image in a buffer; it is left in SRC.
static struct buf readback(VkCommandBuffer cb, struct img im, VkImageLayout from)
{
	struct buf o = buffer(SIZE * SIZE * 4, 0);
	to_layout(cb, im.i, CLR, from, SRC);
	VkBufferImageCopy r = {.imageSubresource = {CLR, 0, 0, 1}, .imageExtent = {SIZE, SIZE, 1}};
	CmdCopyImageToBuffer(cb, im.i, SRC, o.b, 1, &r);
	return o;
}
static VkShaderModule module(const unsigned *code, size_t size)
{
	VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = code};
	VkShaderModule m = VK_NULL_HANDLE;
	VkResult r = CreateShaderModule(dev, &ci, NULL, &m);
	if (r != VK_SUCCESS)
		printf("     vkCreateShaderModule = %d\n", r);
	return m;
}
#define MODULE(name) module(name##_spv, sizeof(name##_spv))

struct push
{
	float color[4], place[4];
};
static VkPipelineLayout push_layout(void)
{
	static VkPipelineLayout l;
	if (!l) {
		VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(struct push)};
		VkPipelineLayoutCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .pushConstantRangeCount = 1,
		                                 .pPushConstantRanges = &pr};
		MUST(CreatePipelineLayout(dev, &ci, NULL, &l));
	}
	return l;
}
static VkPipeline graphics(VkShaderModule frag, VkRenderPass rp, VkFormat color, VkFormat depth, VkSampleCountFlagBits samples,
                           uint32_t ndyn, const VkDynamicState *more)
{
	VkPipelineShaderStageCreateInfo st[2] = {
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = MODULE(tri_vert), .pName = "main"},
	    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag, .pName = "main"}};
	VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
	                                             .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
	VkViewport vp = {0, 0, SIZE, SIZE, 0, 1};
	VkRect2D sc = {{0, 0}, {SIZE, SIZE}};
	bool counts = ndyn && more[0] == VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT;
	VkPipelineViewportStateCreateInfo vs = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = !counts,
	                                        .pViewports = &vp, .scissorCount = !counts, .pScissors = &sc};
	VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1};
	VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
	                                           .rasterizationSamples = samples};
	VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
	                                            .depthTestEnable = depth != 0, .depthWriteEnable = depth != 0,
	                                            .depthCompareOp = VK_COMPARE_OP_LESS};
	VkPipelineColorBlendAttachmentState ba = {.colorWriteMask = 15};
	VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1,
	                                          .pAttachments = &ba};
	VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = ndyn,
	                                       .pDynamicStates = more};
	VkPipelineRenderingCreateInfo pr = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1,
	                                    .pColorAttachmentFormats = &color, .depthAttachmentFormat = depth};
	VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, rp ? NULL : &pr, 0, 2, st, &vi, &ia, NULL, &vs,
	                                   &rs, &ms, &ds, &cb, ndyn ? &dy : NULL, push_layout(), rp, 0, VK_NULL_HANDLE, 0};
	VkPipeline p = VK_NULL_HANDLE;
	VkResult r = st[0].module && frag ? CreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &p) : VK_ERROR_UNKNOWN;
	if (r != VK_SUCCESS)
		printf("     vkCreateGraphicsPipelines = %d\n", r);
	return p;
}
static void draw(VkCommandBuffer cb, VkPipeline p, float r, float g, float b, float z)
{
	struct push c = {{r, g, b, 1}, {z}};
	CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
	CmdPushConstants(cb, push_layout(), VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(c), &c);
	CmdDraw(cb, 3, 1, 0, 0);
}
static VkRenderingAttachmentInfo attach(struct img i, VkImageLayout l, VkAttachmentLoadOp load, float r, float g, float b)
{
	return (VkRenderingAttachmentInfo){VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = i.v, .imageLayout = l, .loadOp = load,
	                                   .storeOp = VK_ATTACHMENT_STORE_OP_STORE, .clearValue.color.float32 = {r, g, b, 1}};
}
static VkRenderingInfo rendering(const VkRenderingAttachmentInfo *c, const VkRenderingAttachmentInfo *d, VkRenderingFlags f)
{
	return (VkRenderingInfo){VK_STRUCTURE_TYPE_RENDERING_INFO, .flags = f, .renderArea = {{0, 0}, {SIZE, SIZE}}, .layerCount = 1,
	                         .colorAttachmentCount = 1, .pColorAttachments = c, .pDepthAttachment = d};
}
#define PX(b, x, y) ((b).p[(y) * SIZE + (x)])
#define RED 0xff0000ffu
#define GREEN 0xff00ff00u
#define BLUE 0xffff0000u
#define RGBA VK_FORMAT_R8G8B8A8_UNORM

// --- dynamic rendering --------------------------------------------------------------------------------------------------------

static int t_rendering_clear_draw(void)
{
	NEED(CmdBeginRendering);
	struct img im = image(RGBA, 1, COLOR);
	VkPipeline p = graphics(MODULE(color_frag), 0, RGBA, 0, 1, 1, (VkDynamicState[]){VK_DYNAMIC_STATE_SCISSOR});
	CHECK(p, "no pipeline");
	VkCommandBuffer cb = begin();
	to_layout(cb, im.i, CLR, 0, TARGET);
	VkRenderingAttachmentInfo a = attach(im, TARGET, VK_ATTACHMENT_LOAD_OP_CLEAR, 1, 0, 0);
	VkRenderingInfo ri = rendering(&a, NULL, 0);
	CmdBeginRendering(cb, &ri);
	CmdSetScissor(cb, 0, 1, &(VkRect2D){{0, 0}, {SIZE / 2, SIZE}});
	draw(cb, p, 0, 1, 0, 0);
	CmdEndRendering(cb);
	struct buf b = readback(cb, im, TARGET);
	run(cb);
	CHECK(PX(b, 5, 5) == GREEN && PX(b, 60, 60) == RED, "%08x %08x", PX(b, 5, 5), PX(b, 60, 60));
	return 0;
}
static int t_rendering_depth(void)
{
	NEED(CmdBeginRendering);
	struct img im = image(RGBA, 1, COLOR), z = image(VK_FORMAT_D16_UNORM, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
	VkPipeline p = graphics(MODULE(color_frag), 0, RGBA, z.f, 1, 0, NULL);
	CHECK(p, "no pipeline");
	VkCommandBuffer cb = begin();
	to_layout(cb, im.i, CLR, 0, TARGET);
	to_layout(cb, z.i, VK_IMAGE_ASPECT_DEPTH_BIT, 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
	VkRenderingAttachmentInfo a = attach(im, TARGET, VK_ATTACHMENT_LOAD_OP_CLEAR, 1, 0, 0);
	VkRenderingAttachmentInfo d = attach(z, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_ATTACHMENT_LOAD_OP_CLEAR, 0.5f, 0, 0);
	VkRenderingInfo ri = rendering(&a, &d, 0);
	CmdBeginRendering(cb, &ri);
	draw(cb, p, 0, 1, 0, 0.25f);
	draw(cb, p, 0, 0, 1, 0.4f); // behind the green one
	CmdEndRendering(cb);
	struct buf b = readback(cb, im, TARGET);
	run(cb);
	CHECK(PX(b, 9, 9) == GREEN, "%08x", PX(b, 9, 9));
	return 0;
}
static int t_rendering_resolve(void)
{
	NEED(CmdBeginRendering);
	struct img ms = image(RGBA, 4, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT), im = image(RGBA, 1, COLOR);
	VkPipeline p = graphics(MODULE(color_frag), 0, RGBA, 0, 4, 0, NULL);
	CHECK(p, "no pipeline");
	VkCommandBuffer cb = begin();
	to_layout(cb, ms.i, CLR, 0, TARGET);
	to_layout(cb, im.i, CLR, 0, TARGET);
	VkRenderingAttachmentInfo a = attach(ms, TARGET, VK_ATTACHMENT_LOAD_OP_CLEAR, 1, 0, 0);
	a.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
	a.resolveImageView = im.v;
	a.resolveImageLayout = TARGET;
	a.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
	VkRenderingInfo ri = rendering(&a, NULL, 0);
	CmdBeginRendering(cb, &ri);
	draw(cb, p, 0, 0, 1, 0);
	CmdEndRendering(cb);
	struct buf b = readback(cb, im, TARGET);
	run(cb);
	CHECK(PX(b, 9, 9) == BLUE, "%08x", PX(b, 9, 9));
	return 0;
}
static int t_rendering_suspend(void)
{
	NEED(CmdBeginRendering);
	struct img im = image(RGBA, 1, COLOR);
	VkPipeline p = graphics(MODULE(color_frag), 0, RGBA, 0, 1, 1, (VkDynamicState[]){VK_DYNAMIC_STATE_SCISSOR});
	VkCommandBuffer cb = begin();
	to_layout(cb, im.i, CLR, 0, TARGET);
	VkRenderingAttachmentInfo a = attach(im, TARGET, VK_ATTACHMENT_LOAD_OP_CLEAR, 1, 0, 0);
	VkRenderingInfo ri = rendering(&a, NULL, VK_RENDERING_SUSPENDING_BIT);
	CmdBeginRendering(cb, &ri);
	CmdSetScissor(cb, 0, 1, &(VkRect2D){{0, 0}, {8, 8}});
	draw(cb, p, 0, 1, 0, 0);
	CmdEndRendering(cb);
	ri.flags = VK_RENDERING_RESUMING_BIT;
	CmdBeginRendering(cb, &ri); // must not clear again
	CmdSetScissor(cb, 0, 1, &(VkRect2D){{8, 8}, {8, 8}});
	draw(cb, p, 0, 0, 1, 0);
	CmdEndRendering(cb);
	struct buf b = readback(cb, im, TARGET);
	run(cb);
	CHECK(PX(b, 2, 2) == GREEN && PX(b, 10, 10) == BLUE && PX(b, 30, 30) == RED, "%08x %08x %08x", PX(b, 2, 2), PX(b, 10, 10),
	      PX(b, 30, 30));
	return 0;
}
static int t_rendering_secondary(void)
{
	NEED(CmdBeginRendering);
	struct img im = image(RGBA, 1, COLOR);
	VkPipeline p = graphics(MODULE(color_frag), 0, RGBA, 0, 1, 0, NULL);
	VkCommandBuffer s = commands(VK_COMMAND_BUFFER_LEVEL_SECONDARY);
	VkFormat f = RGBA;
	VkCommandBufferInheritanceRenderingInfo ir = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO,
	                                              .colorAttachmentCount = 1, .pColorAttachmentFormats = &f, .rasterizationSamples = 1};
	VkCommandBufferInheritanceInfo ih = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO, &ir};
	VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT, &ih};
	OK(BeginCommandBuffer(s, &bi));
	draw(s, p, 0, 1, 0, 0);
	OK(EndCommandBuffer(s));
	VkCommandBuffer cb = begin();
	to_layout(cb, im.i, CLR, 0, TARGET);
	VkRenderingAttachmentInfo a = attach(im, TARGET, VK_ATTACHMENT_LOAD_OP_CLEAR, 1, 0, 0);
	VkRenderingInfo ri = rendering(&a, NULL, VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT);
	CmdBeginRendering(cb, &ri);
	CmdExecuteCommands(cb, 1, &s);
	CmdEndRendering(cb);
	struct buf b = readback(cb, im, TARGET);
	run(cb);
	CHECK(PX(b, 9, 9) == GREEN, "%08x", PX(b, 9, 9));
	return 0;
}
static int t_rendering_views_go(void) // framebuffers kept for views that are destroyed, their handles used again
{
	NEED(CmdBeginRendering);
	struct img im = image(RGBA, 1, COLOR);
	for (int i = 0; i < 50; i++) {
		VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = im.i, .viewType = VK_IMAGE_VIEW_TYPE_2D,
		                            .format = RGBA, .subresourceRange = {CLR, 0, 1, 0, 1}};
		struct img one = im;
		OK(CreateImageView(dev, &vi, NULL, &one.v));
		VkCommandBuffer cb = begin();
		to_layout(cb, im.i, CLR, 0, TARGET);
		VkRenderingAttachmentInfo a = attach(one, TARGET, VK_ATTACHMENT_LOAD_OP_CLEAR, 0, i & 1, 1 - (i & 1));
		VkRenderingInfo ri = rendering(&a, NULL, 0);
		CmdBeginRendering(cb, &ri);
		CmdEndRendering(cb);
		struct buf b = readback(cb, im, TARGET);
		run(cb);
		CHECK(PX(b, 3, 3) == (i & 1 ? GREEN : BLUE), "round %d: %08x", i, PX(b, 3, 3));
		DestroyImageView(dev, one.v, NULL);
	}
	return 0;
}

// --- synchronization2 -------------------------------------------------------------------------------------------------------------

static int t_sync2(void)
{
	NEED(CmdPipelineBarrier2 && QueueSubmit2 && CmdBeginRendering && CmdWriteTimestamp2);
	struct img im = image(RGBA, 1, COLOR);
	VkCommandBuffer cb = begin();
	VkImageMemoryBarrier2 b2 = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, NULL, VK_PIPELINE_STAGE_2_NONE, 0,
	                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
	                            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL, VK_QUEUE_FAMILY_IGNORED,
	                            VK_QUEUE_FAMILY_IGNORED, im.i, {CLR, 0, 1, 0, 1}};
	VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b2};
	CmdPipelineBarrier2(cb, &di);
	VkRenderingAttachmentInfo a = attach(im, VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL, VK_ATTACHMENT_LOAD_OP_CLEAR, 0, 1, 0);
	VkRenderingInfo ri = rendering(&a, NULL, 0);
	CmdBeginRendering(cb, &ri);
	CmdEndRendering(cb);
	b2.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
	b2.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
	b2.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
	b2.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
	b2.oldLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
	b2.newLayout = SRC;
	CmdPipelineBarrier2(cb, &di);
	struct buf o = buffer(SIZE * SIZE * 4, 0);
	VkBufferImageCopy r = {.imageSubresource = {CLR, 0, 0, 1}, .imageExtent = {SIZE, SIZE, 1}};
	CmdCopyImageToBuffer(cb, im.i, SRC, o.b, 1, &r);
	OK(EndCommandBuffer(cb));
	VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	VkFence f;
	OK(CreateFence(dev, &fi, NULL, &f));
	VkCommandBufferSubmitInfo cs = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cb};
	VkSubmitInfo2 si = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .commandBufferInfoCount = 1, .pCommandBufferInfos = &cs};
	OK(QueueSubmit2(queue, 1, &si, f));
	OK(WaitForFences(dev, 1, &f, VK_TRUE, UINT64_MAX));
	CHECK(PX(o, 9, 9) == GREEN, "%08x", PX(o, 9, 9));
	return 0;
}

// --- timeline semaphores ----------------------------------------------------------------------------------------------------------

static VkSemaphore timeline(uint64_t start)
{
	VkSemaphoreTypeCreateInfo t = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, NULL, VK_SEMAPHORE_TYPE_TIMELINE, start};
	VkSemaphoreCreateInfo ci = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &t, 0};
	VkSemaphore s;
	MUST(CreateSemaphore(dev, &ci, NULL, &s));
	return s;
}
static VkResult submit_tl(VkCommandBuffer cb, VkSemaphore w, uint64_t wv, VkSemaphore s, uint64_t sv)
{
	VkPipelineStageFlags st = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	VkTimelineSemaphoreSubmitInfo t = {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, NULL, w ? 1 : 0, &wv, s ? 1 : 0, &sv};
	VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, &t, w ? 1 : 0, &w, &st, cb ? 1 : 0, &cb, s ? 1 : 0, &s};
	return QueueSubmit(queue, 1, &si, VK_NULL_HANDLE);
}
static VkResult wait_tl(uint32_t n, const VkSemaphore *s, const uint64_t *v, bool any, uint64_t ns)
{
	VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, NULL, any ? VK_SEMAPHORE_WAIT_ANY_BIT : 0, n, s, v};
	return WaitSemaphores(dev, &wi, ns);
}
#define S2 2000000000ull
static VkCommandBuffer fill(struct buf b, uint32_t at, uint32_t v)
{
	VkCommandBuffer cb = begin();
	CmdFillBuffer(cb, b.b, at * 4, 4, v);
	MUST(EndCommandBuffer(cb));
	return cb;
}
static int t_timeline_order(void)
{
	NEED(WaitSemaphores);
	VkSemaphore s = timeline(5);
	uint64_t v = 0;
	OK(GetSemaphoreCounterValue(dev, s, &v));
	CHECK(v == 5, "it starts at %llu", (unsigned long long)v);
	struct buf b = buffer(64, 0);
	OK(submit_tl(fill(b, 0, 11), 0, 0, s, 6));
	OK(submit_tl(fill(b, 0, 22), s, 6, s, 7));
	uint64_t want = 7;
	OK(wait_tl(1, &s, &want, false, UINT64_MAX));
	CHECK(b.p[0] == 22, "%u", b.p[0]);
	OK(GetSemaphoreCounterValue(dev, s, &v));
	CHECK(v == 7, "%llu", (unsigned long long)v);
	want = 8;
	CHECK(wait_tl(1, &s, &want, false, 1000000) == VK_TIMEOUT, "a value nobody signals");
	return 0;
}
static int t_timeline_wait_before_signal(void)
{
	NEED(WaitSemaphores);
	VkSemaphore s = timeline(0), done = timeline(0);
	struct buf b = buffer(64, 0);
	OK(submit_tl(fill(b, 0, 33), s, 1, done, 1));
	usleep(20000);
	CHECK(b.p[0] == 0, "it did not wait");
	VkSemaphoreSignalInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, NULL, s, 1};
	OK(SignalSemaphore(dev, &si));
	uint64_t want = 1;
	OK(wait_tl(1, &done, &want, false, S2));
	CHECK(b.p[0] == 33, "%u", b.p[0]);
	return 0;
}
static int t_timeline_early_value(void) // several values pending, the first one waited for
{
	NEED(WaitSemaphores);
	VkSemaphore gate = timeline(0), s = timeline(0);
	struct buf b = buffer(1024, 0);
	for (uint32_t i = 1; i <= 40; i++)
		OK(submit_tl(fill(b, i, i), i == 1 ? gate : 0, 1, s, i));
	VkSemaphoreSignalInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, NULL, gate, 1};
	OK(SignalSemaphore(dev, &si));
	uint64_t want = 1;
	OK(wait_tl(1, &s, &want, false, S2));
	want = 40;
	OK(wait_tl(1, &s, &want, false, S2));
	CHECK(b.p[40] == 40, "%u", b.p[40]);
	return 0;
}
static int t_timeline_wait_mixed(void) // one there already, one still to come
{
	NEED(WaitSemaphores);
	VkSemaphore s[3] = {timeline(9), timeline(0), timeline(3)};
	struct buf b = buffer(64, 0);
	OK(submit_tl(fill(b, 0, 1), 0, 0, s[1], 1));
	uint64_t v[3] = {9, 1, 3};
	OK(wait_tl(3, s, v, false, S2));
	v[0] = 100;
	v[2] = 100;
	OK(wait_tl(3, s, v, true, S2));
	return 0;
}
static VkSemaphore g_late;
static void *signal_late(void *arg)
{
	usleep(30000);
	VkSemaphoreSignalInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, NULL, g_late, 4};
	SignalSemaphore(dev, &si);
	return arg;
}
static int t_timeline_host_threads(void)
{
	NEED(WaitSemaphores);
	g_late = timeline(0);
	pthread_t t;
	pthread_create(&t, NULL, signal_late, NULL);
	uint64_t want = 4;
	VkResult r = wait_tl(1, &g_late, &want, false, S2);
	pthread_join(t, NULL);
	CHECK(r == VK_SUCCESS, "%d", r);
	return 0;
}

// --- host query reset ---------------------------------------------------------------------------------------------------------------

#define NOT_WRITTEN 0x5a5a5a5a5a5a5a5aull
static int unavailable(VkQueryPool q, const char *when, int round)
{
	uint64_t v[4] = {NOT_WRITTEN, NOT_WRITTEN, NOT_WRITTEN, NOT_WRITTEN};
	VkResult r = GetQueryPoolResults(dev, q, 0, 2, sizeof(v), v, 16, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
	CHECK(r == VK_NOT_READY && !v[1] && !v[3], "round %d, %s: %d, value and available: %llx %llx, %llx %llx (5a5a: not written)", round,
	      when, r, (unsigned long long)v[0], (unsigned long long)v[1], (unsigned long long)v[2], (unsigned long long)v[3]);
	return 0;
}
//! Vulkan 1.0 only: what the driver itself says of queries reset in a command buffer.
static int t_queries_plain(void)
{
	VkQueryPoolCreateInfo ci = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 2};
	VkQueryPool q;
	OK(CreateQueryPool(dev, &ci, NULL, &q));
	for (int round = 0; round < 2; round++) {
		VkCommandBuffer cb = begin();
		CmdResetQueryPool(cb, q, 0, 2);
		run(cb);
		if (unavailable(q, "reset by a command", round))
			return 1;
		cb = begin();
		CmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, q, 0);
		CmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, q, 1);
		run(cb);
		uint64_t t[2];
		OK(GetQueryPoolResults(dev, q, 0, 2, sizeof(t), t, 8, VK_QUERY_RESULT_64_BIT));
	}
	DestroyQueryPool(dev, q, NULL);
	return 0;
}
static int t_query_reset(void)
{
	NEED(ResetQueryPool);
	VkQueryPoolCreateInfo ci = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = 8};
	VkQueryPool q;
	OK(CreateQueryPool(dev, &ci, NULL, &q));
	uint64_t last = 0;
	for (int round = 0; round < 20; round++) {
		for (uint32_t i = 0; i < 8; i++)
			ResetQueryPool(dev, q, i, 1);
		if (unavailable(q, "right after the reset", round))
			return 1;
		run(begin()); // some other work takes the reset to the GPU: from here on the driver answers for it
		if (unavailable(q, "reset, and submitted", round))
			return 1;
		VkCommandBuffer cb = begin();
		for (uint32_t i = 0; i < 8; i++)
			CmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, q, i);
		run(cb);
		uint64_t t[8];
		OK(GetQueryPoolResults(dev, q, 0, 8, sizeof(t), t, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
		CHECK(t[7] >= t[0] && t[0] > last, "round %d: a time from before", round);
		last = t[7];
	}
	DestroyQueryPool(dev, q, NULL);
	return 0;
}

//! Queries used again after vkResetQueryPool, read once they are submitted, as ANGLE and SteamVR do: is the answer the new one? For
//! the driver's own reset, run it without the layer (docs/vulkan13.md, "The two dead extensions that everyone is shown").
static int t_query_reuse(void)
{
	NEED(ResetQueryPool);
	VkAttachmentDescription ad = {0, RGBA, 1, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
	                              VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, TARGET};
	VkAttachmentReference ar = {0, TARGET};
	VkSubpassDescription sp = {.colorAttachmentCount = 1, .pColorAttachments = &ar};
	VkRenderPassCreateInfo ri = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, NULL, 0, 1, &ad, 1, &sp, 0, NULL};
	VkRenderPass rp;
	OK(CreateRenderPass(dev, &ri, NULL, &rp));
	struct img im = image(RGBA, 1, COLOR);
	VkFramebufferCreateInfo fi = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, rp, 1, &im.v, SIZE, SIZE, 1};
	VkFramebuffer fb;
	OK(CreateFramebuffer(dev, &fi, NULL, &fb));
	VkPipeline p = graphics(MODULE(color_frag), rp, RGBA, 0, 1, 1, (VkDynamicState[]){VK_DYNAMIC_STATE_SCISSOR});
	CHECK(p, "no pipeline");
	VkQueryPoolCreateInfo ci = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, .queryType = VK_QUERY_TYPE_OCCLUSION, .queryCount = 1};
	VkQueryPool occ, ts;
	OK(CreateQueryPool(dev, &ci, NULL, &occ));
	ci.queryType = VK_QUERY_TYPE_TIMESTAMP;
	OK(CreateQueryPool(dev, &ci, NULL, &ts));
	uint64_t last = 0;
	for (int round = 0; round < 40; round++) {
		ResetQueryPool(dev, occ, 0, 1);
		ResetQueryPool(dev, ts, 0, 1);
		const bool drawn = round % 3 != 0;
		VkCommandBuffer cb = begin();
		VkClearValue cv = {.color.float32 = {0, 0, 0, 1}};
		VkRenderPassBeginInfo bi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, rp, fb, {{0, 0}, {SIZE, SIZE}}, 1, &cv};
		CmdBeginRenderPass(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
		CmdSetScissor(cb, 0, 1, &(VkRect2D){{0, 0}, {drawn ? SIZE : 0, SIZE}}); // empty: nothing passes
		CmdBeginQuery(cb, occ, 0, 0);
		draw(cb, p, 1, 1, 1, 0);
		CmdEndQuery(cb, occ, 0);
		CmdEndRenderPass(cb);
		CmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, ts, 0);
		OK(EndCommandBuffer(cb));
		VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
		OK(QueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
		uint64_t n = NOT_WRITTEN, t = NOT_WRITTEN;
		VkResult r1, r2;
		int looks = 0;
		do // from right after the submission, without waiting: "not ready" is right, an old answer is not
			r1 = GetQueryPoolResults(dev, ts, 0, 1, 8, &t, 8, VK_QUERY_RESULT_64_BIT);
		while (r1 == VK_NOT_READY && ++looks < 100000);
		do
			r2 = GetQueryPoolResults(dev, occ, 0, 1, 8, &n, 8, VK_QUERY_RESULT_64_BIT);
		while (r2 == VK_NOT_READY && ++looks < 200000);
		OK(QueueWaitIdle(queue));
		CHECK(r1 == VK_SUCCESS && r2 == VK_SUCCESS, "round %d: %d %d", round, r1, r2);
		CHECK(t > last, "round %d: the time of the round before", round);
		CHECK(!!n == drawn, "round %d: %llu samples, %s drawn", round, (unsigned long long)n, drawn ? "something was" : "nothing was");
		last = t;
	}
	DestroyQueryPool(dev, occ, NULL);
	DestroyQueryPool(dev, ts, NULL);
	return 0;
}

// --- copy_commands2 -----------------------------------------------------------------------------------------------------------------

static int t_copy2(void)
{
	NEED(CmdCopyBuffer2 && CmdBlitImage2);
	struct buf in = buffer(SIZE * SIZE * 4, 0), mid = buffer(SIZE * SIZE * 4, 0), out = buffer(SIZE * SIZE * 4, 0);
	for (uint32_t i = 0; i < SIZE * SIZE; i++)
		in.p[i] = i * 2654435761u;
	struct img a = image(RGBA, 1, COLOR), c = image(RGBA, 1, COLOR), e = image(RGBA, 1, COLOR);
	VkCommandBuffer cb = begin();
	VkBufferCopy2 bc[2] = {{VK_STRUCTURE_TYPE_BUFFER_COPY_2, NULL, 0, 0, SIZE * SIZE * 2},
	                       {VK_STRUCTURE_TYPE_BUFFER_COPY_2, NULL, SIZE * SIZE * 2, SIZE * SIZE * 2, SIZE * SIZE * 2}};
	CmdCopyBuffer2(cb, &(VkCopyBufferInfo2){VK_STRUCTURE_TYPE_COPY_BUFFER_INFO_2, NULL, in.b, mid.b, 2, bc});
	VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT};
	CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
	to_layout(cb, a.i, CLR, 0, DST);
	to_layout(cb, c.i, CLR, 0, DST);
	to_layout(cb, e.i, CLR, 0, DST);
	const VkImageSubresourceLayers sr = {CLR, 0, 0, 1};
	const VkExtent3D ex = {SIZE, SIZE, 1};
	VkBufferImageCopy2 bi = {VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2, NULL, 0, 0, 0, sr, {0}, ex};
	CmdCopyBufferToImage2(cb, &(VkCopyBufferToImageInfo2){VK_STRUCTURE_TYPE_COPY_BUFFER_TO_IMAGE_INFO_2, NULL, mid.b, a.i, DST, 1, &bi});
	to_layout(cb, a.i, CLR, DST, SRC);
	VkImageCopy2 ic = {VK_STRUCTURE_TYPE_IMAGE_COPY_2, NULL, sr, {0}, sr, {0}, ex};
	CmdCopyImage2(cb, &(VkCopyImageInfo2){VK_STRUCTURE_TYPE_COPY_IMAGE_INFO_2, NULL, a.i, SRC, c.i, DST, 1, &ic});
	to_layout(cb, c.i, CLR, DST, SRC);
	VkImageBlit2 ib = {VK_STRUCTURE_TYPE_IMAGE_BLIT_2, NULL, sr, {{0}, {SIZE, SIZE, 1}}, sr, {{0}, {SIZE, SIZE, 1}}};
	CmdBlitImage2(cb, &(VkBlitImageInfo2){VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2, NULL, c.i, SRC, e.i, DST, 1, &ib, VK_FILTER_NEAREST});
	to_layout(cb, e.i, CLR, DST, SRC);
	CmdCopyImageToBuffer2(cb, &(VkCopyImageToBufferInfo2){VK_STRUCTURE_TYPE_COPY_IMAGE_TO_BUFFER_INFO_2, NULL, e.i, SRC, out.b, 1, &bi});
	run(cb);
	CHECK(!memcmp(in.p, out.p, SIZE * SIZE * 4), "not what was put in: %08x for %08x", out.p[77], in.p[77]);
	return 0;
}

// --- imageless framebuffers -----------------------------------------------------------------------------------------------------------

static int t_imageless(void)
{
	NEED(has("VK_KHR_imageless_framebuffer") || version >= VK_API_VERSION_1_2);
	VkAttachmentDescription ad = {0, RGBA, 1, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
	                              VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, TARGET};
	VkAttachmentReference ar = {0, TARGET};
	VkSubpassDescription sp = {.colorAttachmentCount = 1, .pColorAttachments = &ar};
	VkRenderPassCreateInfo ri = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, NULL, 0, 1, &ad, 1, &sp, 0, NULL};
	VkRenderPass rp;
	OK(CreateRenderPass(dev, &ri, NULL, &rp));
	VkFormat f = RGBA;
	VkFramebufferAttachmentImageInfo ai = {VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENT_IMAGE_INFO, NULL, 0, COLOR, SIZE, SIZE, 1, 1, &f};
	VkFramebufferAttachmentsCreateInfo ac = {VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENTS_CREATE_INFO, NULL, 1, &ai};
	VkFramebufferCreateInfo fi = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, &ac, VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT, rp, 1, NULL,
	                              SIZE, SIZE, 1};
	VkFramebuffer fb;
	OK(CreateFramebuffer(dev, &fi, NULL, &fb));
	VkPipeline p = graphics(MODULE(color_frag), rp, RGBA, 0, 1, 1, (VkDynamicState[]){VK_DYNAMIC_STATE_SCISSOR});
	struct img im[2] = {image(RGBA, 1, COLOR), image(RGBA, 1, COLOR)};
	for (int i = 0; i < 4; i++) {
		VkCommandBuffer cb = begin();
		VkRenderPassAttachmentBeginInfo ab = {VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO, NULL, 1, &im[i & 1].v};
		VkClearValue cv = {.color.float32 = {1, 0, 0, 1}};
		VkRenderPassBeginInfo bi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, &ab, rp, fb, {{0, 0}, {SIZE, SIZE}}, 1, &cv};
		CmdBeginRenderPass(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
		CmdSetScissor(cb, 0, 1, &(VkRect2D){{0, 0}, {8, 8}});
		draw(cb, p, 0, i & 1, 1 - (i & 1), 0);
		CmdEndRenderPass(cb);
		struct buf b = readback(cb, im[i & 1], TARGET);
		run(cb);
		CHECK(PX(b, 2, 2) == (i & 1 ? GREEN : BLUE) && PX(b, 30, 30) == RED, "%08x %08x", PX(b, 2, 2), PX(b, 30, 30));
	}
	DestroyFramebuffer(dev, fb, NULL);
	return 0;
}

// --- maintenance4, format flags ---------------------------------------------------------------------------------------------------------

static bool same_reqs(const VkMemoryRequirements *a, const VkMemoryRequirements *b)
{
	return a->size == b->size && a->alignment == b->alignment && a->memoryTypeBits == b->memoryTypeBits;
}
static int t_maintenance4(void)
{
	NEED(GetDeviceBufferMemoryRequirements && GetDeviceImageMemoryRequirements);
	VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 12345, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
	VkBuffer b;
	OK(CreateBuffer(dev, &bi, NULL, &b));
	VkMemoryRequirements r;
	GetBufferMemoryRequirements(dev, b, &r);
	VkMemoryRequirements2 r2 = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
	GetDeviceBufferMemoryRequirements(dev, &(VkDeviceBufferMemoryRequirements){VK_STRUCTURE_TYPE_DEVICE_BUFFER_MEMORY_REQUIREMENTS, NULL, &bi}, &r2);
	CHECK(same_reqs(&r, &r2.memoryRequirements), "a buffer's size %llu for %llu",
	      (unsigned long long)r2.memoryRequirements.size, (unsigned long long)r.size);
	VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = RGBA, .extent = {100, 50, 1},
	                        .mipLevels = 3, .arrayLayers = 2, .samples = 1, .usage = COLOR};
	VkImage im;
	OK(CreateImage(dev, &ii, NULL, &im));
	GetImageMemoryRequirements(dev, im, &r);
	GetDeviceImageMemoryRequirements(dev, &(VkDeviceImageMemoryRequirements){VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS, NULL, &ii, 0}, &r2);
	CHECK(same_reqs(&r, &r2.memoryRequirements), "an image's size %llu for %llu",
	      (unsigned long long)r2.memoryRequirements.size, (unsigned long long)r.size);
	return 0;
}
static int t_format_flags2(void)
{
	NEED(has("VK_KHR_format_feature_flags2") || version >= VK_API_VERSION_1_3);
	VkFormatProperties3 p3 = {VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
	VkFormatProperties2 p2 = {VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, &p3};
	GetPhysicalDeviceFormatProperties2(pd, VK_FORMAT_D16_UNORM, &p2);
	CHECK((p3.optimalTilingFeatures & 0xffffffff) == p2.formatProperties.optimalTilingFeatures, "%llx for %x",
	      (unsigned long long)p3.optimalTilingFeatures, p2.formatProperties.optimalTilingFeatures);
	CHECK(p3.optimalTilingFeatures & VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT, "no comparison on D16");
	return 0;
}

// --- shaders ---------------------------------------------------------------------------------------------------------------------------------

struct set
{
	VkDescriptorSetLayout l;
	VkDescriptorSet s;
	VkPipelineLayout pl;
};
static struct set make_set(uint32_t ntex, VkDescriptorBindingFlags bf, uint32_t push)
{
	struct set o;
	VkDescriptorSetLayoutBinding b[2] = {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
	                                     {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, ntex, VK_SHADER_STAGE_COMPUTE_BIT, NULL}};
	VkDescriptorBindingFlags fl[2] = {0, bf};
	VkDescriptorSetLayoutBindingFlagsCreateInfo bi = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO, NULL, 2, fl};
	bool uab = bf & VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;
	VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, bf ? &bi : NULL,
	                                      uab ? VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT : 0, ntex ? 2 : 1, b};
	MUST(CreateDescriptorSetLayout(dev, &li, NULL, &o.l));
	VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, ntex ? ntex : 1}};
	VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL,
	                                 uab ? VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT : 0, 1, 2, ps};
	VkDescriptorPool p;
	MUST(CreateDescriptorPool(dev, &pi, NULL, &p));
	VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, p, 1, &o.l};
	MUST(AllocateDescriptorSets(dev, &ai, &o.s));
	VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, push};
	VkPipelineLayoutCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &o.l, push ? 1 : 0, &pr};
	MUST(CreatePipelineLayout(dev, &ci, NULL, &o.pl));
	return o;
}
static void set_buffer(VkDescriptorSet s, VkBuffer b)
{
	VkDescriptorBufferInfo i = {b, 0, VK_WHOLE_SIZE};
	VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, s, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &i, NULL};
	UpdateDescriptorSets(dev, 1, &w, 0, NULL);
}
static void set_texture(VkDescriptorSet s, uint32_t at, VkImageView v)
{
	static VkSampler sm;
	VkSamplerCreateInfo ci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	if (!sm)
		MUST(CreateSampler(dev, &ci, NULL, &sm));
	VkDescriptorImageInfo i = {sm, v, VK_IMAGE_LAYOUT_GENERAL};
	VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, s, 1, at, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &i, NULL, NULL};
	UpdateDescriptorSets(dev, 1, &w, 0, NULL);
}
static VkPipeline compute(VkShaderModule m, VkPipelineLayout l, const VkSpecializationInfo *sp, VkPipelineShaderStageCreateFlags fl)
{
	VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0,
	                                  {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, fl, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", sp},
	                                  l, VK_NULL_HANDLE, 0};
	VkPipeline p = VK_NULL_HANDLE;
	VkResult r = m ? CreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &p) : VK_ERROR_UNKNOWN;
	if (r != VK_SUCCESS)
		printf("     vkCreateComputePipelines = %d\n", r);
	return p;
}
static void dispatch(VkCommandBuffer cb, VkPipeline p, struct set s, uint32_t n)
{
	CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
	CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.pl, 0, 1, &s.s, 0, NULL);
	CmdDispatch(cb, n, 1, 1);
}

static int t_shader_later(void) // zeroed shared memory, a size from a specialization constant, select, debugPrintf
{
	NEED(version >= VK_API_VERSION_1_3 || (has("VK_KHR_zero_initialize_workgroup_memory") && has("VK_KHR_maintenance4")));
	struct set s = make_set(0, 0, 0);
	struct buf b = buffer(4096, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
	set_buffer(s.s, b.b);
	uint32_t data[2] = {16, 7};
	VkSpecializationMapEntry me[2] = {{0, 0, 4}, {1, 4, 4}};
	VkSpecializationInfo sp = {2, me, 8, data};
	VkPipeline p = compute(MODULE(later_comp), s.pl, &sp, 0);
	CHECK(p, "no pipeline");
	VkCommandBuffer cb = begin();
	dispatch(cb, p, s, 4);
	run(cb);
	for (uint32_t i = 0; i < 64; i++)
		CHECK(b.p[i] == 160000 + (i % 2 ? 56u : 34u) + 7, "%u: %u", i, b.p[i]);
	CHECK(b.p[64] == 0, "the size is not 16");
	return 0;
}
static int fragment_half(VkShaderModule m)
{
	struct img im = image(RGBA, 1, COLOR);
	VkPipeline p = graphics(m, 0, RGBA, 0, 1, 0, NULL);
	CHECK(p, "no pipeline");
	VkCommandBuffer cb = begin();
	to_layout(cb, im.i, CLR, 0, TARGET);
	VkRenderingAttachmentInfo a = attach(im, TARGET, VK_ATTACHMENT_LOAD_OP_CLEAR, 1, 0, 0);
	VkRenderingInfo ri = rendering(&a, NULL, 0);
	CmdBeginRendering(cb, &ri);
	draw(cb, p, 0, 1, 0, 0);
	CmdEndRendering(cb);
	struct buf b = readback(cb, im, TARGET);
	run(cb);
	CHECK(PX(b, 5, 5) == RED && PX(b, 50, 5) == GREEN, "%08x %08x", PX(b, 5, 5), PX(b, 50, 5));
	return 0;
}
static int t_shader_terminate(void)
{
	NEED((has("VK_KHR_shader_terminate_invocation") || version >= VK_API_VERSION_1_3) && CmdBeginRendering);
	return fragment_half(MODULE(terminate_frag));
}

// --- probes: the driver's own, hidden by it for this GPU ------------------------------------------------------------------------------------

static int t_probe_demote(void)
{
	NEED(has("VK_EXT_shader_demote_to_helper_invocation") && CmdBeginRendering);
	return fragment_half(MODULE(demote_frag));
}
static int t_probe_dynamic_state(void)
{
	NEED(has("VK_EXT_extended_dynamic_state") && CmdBeginRendering);
	const VkDynamicState dy[] = {VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT, VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT, VK_DYNAMIC_STATE_CULL_MODE,
	                             VK_DYNAMIC_STATE_FRONT_FACE, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
	                             VK_DYNAMIC_STATE_DEPTH_COMPARE_OP};
	struct img im = image(RGBA, 1, COLOR), z = image(VK_FORMAT_D16_UNORM, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
	VkPipeline p = graphics(MODULE(color_frag), 0, RGBA, z.f, 1, COUNT(dy), dy);
	CHECK(p, "no pipeline");
	VkCommandBuffer cb = begin();
	to_layout(cb, im.i, CLR, 0, TARGET);
	to_layout(cb, z.i, VK_IMAGE_ASPECT_DEPTH_BIT, 0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
	VkRenderingAttachmentInfo a = attach(im, TARGET, VK_ATTACHMENT_LOAD_OP_CLEAR, 1, 0, 0);
	VkRenderingAttachmentInfo d = attach(z, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_ATTACHMENT_LOAD_OP_CLEAR, 0.5f, 0, 0);
	VkRenderingInfo ri = rendering(&a, &d, 0);
	CmdBeginRendering(cb, &ri);
	CmdSetViewportWithCount(cb, 1, &(VkViewport){0, 0, SIZE, SIZE, 0, 1});
	CmdSetFrontFace(cb, VK_FRONT_FACE_COUNTER_CLOCKWISE);
	const VkCullModeFlags cull[4] = {VK_CULL_MODE_NONE, VK_CULL_MODE_FRONT_BIT, VK_CULL_MODE_BACK_BIT, VK_CULL_MODE_NONE};
	for (int i = 0; i < 4; i++) { // four strips; the last one fails its depth test
		CmdSetScissorWithCount(cb, 1, &(VkRect2D){{16 * i, 0}, {16, SIZE}});
		CmdSetCullMode(cb, cull[i]);
		CmdSetDepthTestEnable(cb, i == 3);
		CmdSetDepthWriteEnable(cb, VK_FALSE);
		CmdSetDepthCompareOp(cb, VK_COMPARE_OP_LESS);
		draw(cb, p, 0, 1, 0, 0.75f);
	}
	CmdEndRendering(cb);
	struct buf b = readback(cb, im, TARGET);
	run(cb);
	uint32_t x[4] = {PX(b, 8, 8), PX(b, 24, 8), PX(b, 40, 8), PX(b, 56, 8)};
	CHECK(x[0] == GREEN && x[1] != x[2] && (x[1] == RED || x[2] == RED) && x[3] == RED, "%08x %08x %08x %08x", x[0], x[1], x[2], x[3]);
	return 0;
}
//! The set is written a second time at `when`: 0 after the bind, 1 after the dispatch, 2 after the end of the recording.
//! *read: 255 for the texture set last, 51 for the one set at the bind.
static int after_bind(VkDescriptorBindingFlags fl, int when, uint32_t *read)
{
	struct set s = make_set(1, fl, 0);
	struct buf b = buffer(64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
	set_buffer(s.s, b.b);
	struct img t[2];
	VkCommandBuffer cb = begin();
	for (int i = 0; i < 2; i++) {
		t[i] = image(RGBA, 1, COLOR | VK_IMAGE_USAGE_SAMPLED_BIT);
		to_layout(cb, t[i].i, CLR, 0, TARGET);
		VkRenderingAttachmentInfo a = attach(t[i], TARGET, VK_ATTACHMENT_LOAD_OP_CLEAR, i ? 1 : 0.2f, 0, 0);
		VkRenderingInfo ri = rendering(&a, NULL, 0);
		CmdBeginRendering(cb, &ri);
		CmdEndRendering(cb);
		to_layout(cb, t[i].i, CLR, TARGET, VK_IMAGE_LAYOUT_GENERAL);
	}
	run(cb);
	set_texture(s.s, 0, t[0].v);
	VkPipeline p = compute(MODULE(sample1_comp), s.pl, NULL, 0);
	CHECK(p, "no pipeline");
	cb = begin();
	CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
	CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.pl, 0, 1, &s.s, 0, NULL);
	if (when == 0)
		set_texture(s.s, 0, t[1].v);
	CmdDispatch(cb, 1, 1, 1);
	if (when == 1)
		set_texture(s.s, 0, t[1].v);
	MUST(EndCommandBuffer(cb));
	if (when == 2)
		set_texture(s.s, 0, t[1].v);
	VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
	OK(QueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
	OK(QueueWaitIdle(queue));
	*read = b.p[0];
	return 0;
}
static int t_probe_update_after_bind(void)
{
	NEED(indexing.descriptorBindingSampledImageUpdateAfterBind && CmdBeginRendering);
	uint32_t r = 0;
	if (after_bind(VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT, 2, &r))
		return 1;
	CHECK(r == 255, "it read %u: 255 is the texture set last, 51 the one set at the bind", r);
	return 0;
}
//! Not allowed by Vulkan 1.1: only to know when the driver takes a set's contents. Asked for by name, never in a run of all.
static int t_unsafe_set_moments(void)
{
	NEED(CmdBeginRendering);
	static const char *const at[] = {"between bind and dispatch", "between dispatch and end", "between end and submission"};
	for (int i = 0; i < 3; i++) {
		uint32_t r = 0;
		if (after_bind(0, i, &r))
			return 1;
		printf("     written again %s: %s (%u)\n", at[i], r == 255 ? "the new one is read" : r == 51 ? "the old one is read" : "?", r);
	}
	return 0;
}
//! What the driver says of descriptor indexing, as the layer passes it on.
static int t_probe_indexing_list(void)
{
	NEED(has("VK_EXT_descriptor_indexing"));
#define P(f) printf("     %d %s\n", indexing.f, #f);
	P(shaderSampledImageArrayNonUniformIndexing) P(shaderStorageBufferArrayNonUniformIndexing)
	P(shaderUniformTexelBufferArrayNonUniformIndexing) P(shaderUniformTexelBufferArrayDynamicIndexing)
	P(shaderStorageTexelBufferArrayDynamicIndexing) P(descriptorBindingSampledImageUpdateAfterBind)
	P(descriptorBindingUpdateUnusedWhilePending) P(descriptorBindingPartiallyBound)
	P(descriptorBindingVariableDescriptorCount) P(runtimeDescriptorArray)
#undef P
	return 0;
}
static int t_probe_nonuniform(void)
{
	NEED(has("VK_EXT_descriptor_indexing") && CmdBeginRendering);
	struct set s = make_set(4, VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT, 0);
	struct buf b = buffer(1024, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
	set_buffer(s.s, b.b);
	VkCommandBuffer cb = begin();
	for (int i = 0; i < 4; i++) {
		struct img t = image(RGBA, 1, COLOR | VK_IMAGE_USAGE_SAMPLED_BIT);
		to_layout(cb, t.i, CLR, 0, TARGET);
		VkRenderingAttachmentInfo a = attach(t, TARGET, VK_ATTACHMENT_LOAD_OP_CLEAR, (i + 1) * 0.2f, 0, 0);
		VkRenderingInfo ri = rendering(&a, NULL, 0);
		CmdBeginRendering(cb, &ri);
		CmdEndRendering(cb);
		to_layout(cb, t.i, CLR, TARGET, VK_IMAGE_LAYOUT_GENERAL);
		set_texture(s.s, i, t.v);
	}
	VkPipeline p = compute(MODULE(indexing_comp), s.pl, NULL, 0);
	CHECK(p, "no pipeline");
	dispatch(cb, p, s, 1);
	run(cb);
	for (uint32_t i = 0; i < 64; i++)
		CHECK(b.p[i] == (i % 4 + 1) * 51, "%u: %u for %u", i, b.p[i], (i % 4 + 1) * 51);
	return 0;
}
static int t_probe_buffer_address(void)
{
	NEED((has("VK_KHR_buffer_device_address") || has("VK_EXT_buffer_device_address")) && GetBufferDeviceAddress);
	const VkBufferUsageFlags u = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
	struct buf a = buffer(64, u), b = buffer(64, u);
	a.p[1] = 41;
	VkDeviceAddress at[2] = {
	    GetBufferDeviceAddress(dev, &(VkBufferDeviceAddressInfo){VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, NULL, a.b}),
	    GetBufferDeviceAddress(dev, &(VkBufferDeviceAddressInfo){VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, NULL, b.b})};
	CHECK(at[0] && at[1] && at[0] != at[1], "addresses %llx %llx", (unsigned long long)at[0], (unsigned long long)at[1]);
	struct set s = make_set(0, 0, 16);
	set_buffer(s.s, b.b);
	VkPipeline p = compute(MODULE(address_comp), s.pl, NULL, 0);
	CHECK(p, "no pipeline");
	VkCommandBuffer cb = begin();
	CmdPushConstants(cb, s.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, at);
	dispatch(cb, p, s, 1);
	run(cb);
	CHECK(b.p[0] == 42, "%u", b.p[0]);
	return 0;
}
static int t_probe_scalar_layout(void)
{
	NEED(has("VK_EXT_scalar_block_layout"));
	struct set s = make_set(0, 0, 28);
	struct buf b = buffer(64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
	set_buffer(s.s, b.b);
	VkPipeline p = compute(MODULE(scalar_comp), s.pl, NULL, 0);
	CHECK(p, "no pipeline");
	float c[7] = {1, 2, 3, 4, 5, 6, 7};
	VkCommandBuffer cb = begin();
	CmdPushConstants(cb, s.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 28, c);
	dispatch(cb, p, s, 1);
	run(cb);
	CHECK(b.p[0] == 257, "%u for 257", b.p[0]);
	return 0;
}
static int t_probe_float16_int8(void)
{
	NEED(has("VK_KHR_shader_float16_int8"));
	struct set s = make_set(0, 0, 0);
	struct buf b = buffer(64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
	b.p[1] = 10;
	b.p[2] = 100;
	set_buffer(s.s, b.b);
	VkPipeline p = compute(MODULE(small_comp), s.pl, NULL, 0);
	CHECK(p, "no pipeline");
	VkCommandBuffer cb = begin();
	dispatch(cb, p, s, 1);
	run(cb);
	CHECK(b.p[0] == 5000 + 200 - 56, "%u for 5144", b.p[0]);
	return 0;
}

static const struct test
{
	const char *name;
	int (*fn)(void);
} tests[] = {
#define T(f) {#f, t_##f},
    T(rendering_clear_draw) T(rendering_depth) T(rendering_resolve) T(rendering_suspend) T(rendering_secondary) T(rendering_views_go)
    T(sync2) T(timeline_order) T(timeline_wait_before_signal) T(timeline_early_value) T(timeline_wait_mixed) T(timeline_host_threads)
    T(queries_plain) T(query_reset) T(query_reuse) T(copy2) T(imageless) T(maintenance4) T(format_flags2) T(shader_later) T(shader_terminate)
    T(probe_demote) T(probe_dynamic_state) T(probe_update_after_bind) T(probe_nonuniform) T(probe_buffer_address)
    T(probe_scalar_layout) T(probe_float16_int8) T(probe_indexing_list) T(unsafe_set_moments)
#undef T
};

// --- the device, with every feature under test that it says it has ---------------------------------------------------------------------------

static PFN_vkVoidFunction any(PFN_vkGetDeviceProcAddr get, const char *name)
{
	static const char *const sfx[] = {"", "KHR", "EXT"};
	PFN_vkVoidFunction f = NULL;
	for (int i = 0; i < 3 && !f; i++) {
		char n[100];
		snprintf(n, sizeof(n), "%s%s", name, sfx[i]);
		f = get(dev, n);
	}
	return f;
}

static bool start(void)
{
	void *lib = dlopen("libvulkan.so.1", RTLD_NOW);
	PFN_vkGetInstanceProcAddr gipa = lib ? (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr") : NULL;
	if (!gipa) {
		printf("no libvulkan.so.1: %s\n", dlerror());
		return false;
	}
	VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "vk13test", .apiVersion = VK_API_VERSION_1_3};
	VkInstanceCreateInfo ii = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
	MUST(((PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance"))(&ii, NULL, &inst));
#define X(f) f = (PFN_vk##f)gipa(inst, "vk" #f);
	INSTANCE(X)
#undef X
	uint32_t n = 1;
	EnumeratePhysicalDevices(inst, &n, &pd);
	if (!n)
		return false;
	VkPhysicalDeviceProperties2 pr = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
	GetPhysicalDeviceProperties2(pd, &pr);
	GetPhysicalDeviceMemoryProperties(pd, &mem);
	version = pr.properties.apiVersion;
	next = COUNT(exts);
	EnumerateDeviceExtensionProperties(pd, NULL, &next, exts);
	printf("%s, Vulkan %u.%u.%u, %u extensions\n", pr.properties.deviceName, VK_API_VERSION_MAJOR(version), VK_API_VERSION_MINOR(version),
	       VK_API_VERSION_PATCH(version), next);

	static const char *const want[] = {
	    "VK_KHR_synchronization2", "VK_KHR_timeline_semaphore", "VK_KHR_dynamic_rendering", "VK_KHR_depth_stencil_resolve",
	    "VK_KHR_create_renderpass2", "VK_KHR_copy_commands2", "VK_KHR_imageless_framebuffer", "VK_KHR_image_format_list",
	    "VK_EXT_host_query_reset", "VK_KHR_maintenance4", "VK_KHR_format_feature_flags2", "VK_KHR_shader_terminate_invocation",
	    "VK_KHR_zero_initialize_workgroup_memory", "VK_KHR_shader_non_semantic_info", "VK_EXT_extended_dynamic_state",
	    "VK_EXT_descriptor_indexing", "VK_KHR_buffer_device_address", "VK_EXT_scalar_block_layout", "VK_KHR_shader_float16_int8",
	    "VK_EXT_shader_demote_to_helper_invocation"};
	const char *on[COUNT(want)];
	uint32_t non = 0;
	for (uint32_t i = 0; i < COUNT(want); i++)
		if (has(want[i]))
			on[non++] = want[i];

	// asked with the core structures when the version has them, with the extensions' own otherwise
	VkPhysicalDeviceVulkan13Features v13 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
	VkPhysicalDeviceVulkan12Features v12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
	VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
	static union { VkBaseOutStructure s; char room[128]; } one[16];
	static const struct { const char *ext; VkStructureType t; } single[] = {
	    {"VK_KHR_synchronization2", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES},
	    {"VK_KHR_timeline_semaphore", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES},
	    {"VK_KHR_dynamic_rendering", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES},
	    {"VK_KHR_imageless_framebuffer", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGELESS_FRAMEBUFFER_FEATURES},
	    {"VK_EXT_host_query_reset", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES},
	    {"VK_KHR_maintenance4", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_FEATURES},
	    {"VK_KHR_shader_terminate_invocation", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_TERMINATE_INVOCATION_FEATURES},
	    {"VK_KHR_zero_initialize_workgroup_memory", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ZERO_INITIALIZE_WORKGROUP_MEMORY_FEATURES},
	    {"VK_EXT_descriptor_indexing", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES},
	    {"VK_KHR_buffer_device_address", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES},
	    {"VK_EXT_scalar_block_layout", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES},
	    {"VK_KHR_shader_float16_int8", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES},
	    {"VK_EXT_shader_demote_to_helper_invocation", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DEMOTE_TO_HELPER_INVOCATION_FEATURES},
	    {"VK_EXT_extended_dynamic_state", VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT}};
	bool core = version >= VK_API_VERSION_1_3;
	if (core) {
		f2.pNext = &v12;
		v12.pNext = &v13;
	}
	for (uint32_t i = 0; i < COUNT(single); i++) {
		if (!has(single[i].ext) || (core && i != COUNT(single) - 1))
			continue;
		// full of "true": a driver leaves a structure it does not know as it was, and a layer must not take that for an answer
		for (uint32_t k = sizeof(VkBaseOutStructure) / 4; k < sizeof(one[i].room) / 4; k++)
			((VkBool32 *)&one[i])[k] = VK_TRUE;
		one[i].s.sType = single[i].t;
		one[i].s.pNext = f2.pNext;
		f2.pNext = &one[i].s;
	}
	GetPhysicalDeviceFeatures2(pd, &f2);
	f2.features.robustBufferAccess = VK_FALSE;
	VkPhysicalDeviceFeatures2 again = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &indexing};
	indexing.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES;
	if (has("VK_EXT_descriptor_indexing"))
		GetPhysicalDeviceFeatures2(pd, &again);
	float prio = 1;
	VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio};
	VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f2, 0, 1, &qi, 0, NULL, non, on, NULL};
	MUST(CreateDevice(pd, &di, NULL, &dev));
#define X(f) f = (PFN_vk##f)any(GetDeviceProcAddr, "vk" #f);
	DEVICE(X)
#undef X
	GetDeviceQueue(dev, 0, 0, &queue);
	VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	MUST(CreateCommandPool(dev, &pi, NULL, &pool));
	return true;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0); // a driver that crashes must not take the last line with it
	if (!start())
		return 99;
	for (uint32_t i = 0; i < COUNT(tests); i++) {
		bool chosen = argc < 2 && strncmp(tests[i].name, "unsafe", 6) != 0;
		for (int k = 1; k < argc; k++)
			chosen |= !strncmp(tests[i].name, argv[k], strlen(argv[k]));
		if (!chosen)
			continue;
		printf("...  %s\n", tests[i].name);
		int r = tests[i].fn();
		printf("%s %s\n", r < 0 ? "skip" : r ? "FAIL" : "ok  ", tests[i].name);
		r < 0 ? skips++ : r ? failures++ : passes++;
	}
	DeviceWaitIdle(dev);
	DestroyDevice(dev, NULL); // (its objects are left to it: the program ends here)
	DestroyInstance(inst, NULL);
	printf("%d ok, %d failed, %d skipped\n", passes, failures, skips);
	return failures;
}
