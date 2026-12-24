// test_appcopy_gpu.c: the layer's copy of an app's two eyes (quest1_appcopy.c) on any Vulkan driver: each eye in its place, right way up, its
// edge repeated around it, linear light encoded. Exits 77 without a driver. Built and run by tests/test_app_picture.py.
#define _GNU_SOURCE
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>

struct device
{
	VkDevice handle;
	PFN_vkGetDeviceProcAddr gdpa;
	PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout;
	PFN_vkCreatePipelineLayout CreatePipelineLayout;
	PFN_vkCreateRenderPass CreateRenderPass;
	PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines;
	PFN_vkAllocateCommandBuffers AllocateCommandBuffers;
};
static uint32_t qs_scene_w = 1500;
static _Atomic uint64_t qs_app_ns;
static bool qs_pictured(void) { return true; }
static bool qs_streaming(void) { return false; }
static uint64_t now_ns(void) { return 1; }
#define LOG(...) printf(__VA_ARGS__)
static const void *find_struct(const void *chain, VkStructureType type)
{
	for (const VkBaseInStructure *s = chain; s; s = s->pNext)
		if (s->sType == type)
			return s;
	return NULL;
}
#include "quest1_appcopy.c"

#define OK(x) \
	do { \
		VkResult r_ = (x); \
		if (r_ != VK_SUCCESS) { \
			printf("line %d: %s: %d\n", __LINE__, #x, r_); \
			exit(1); \
		} \
	} while (0)
static VkPhysicalDevice phys;
static VkDevice dev;
static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags want)
{
	VkPhysicalDeviceMemoryProperties p;
	vkGetPhysicalDeviceMemoryProperties(phys, &p);
	for (uint32_t i = 0; i < p.memoryTypeCount; i++)
		if ((bits & (1u << i)) && (p.memoryTypes[i].propertyFlags & want) == want)
			return i;
	exit(1);
}
static VkImage image(uint32_t w, uint32_t h, VkFormat f, VkImageUsageFlags u, VkImageView *view, bool external)
{
	const VkExternalMemoryImageCreateInfo ex = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, NULL, 0};
	VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, f, {w, h, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT,
	                        VK_IMAGE_TILING_OPTIMAL, u};
	VkImage img;
	OK(vkCreateImage(dev, &ci, NULL, &img));
	ci.pNext = external ? &ex : NULL;
	qap_note_image(img, &ci);
	VkMemoryRequirements mr;
	vkGetImageMemoryRequirements(dev, img, &mr);
	VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, memory_type(mr.memoryTypeBits, 0)};
	VkDeviceMemory m;
	OK(vkAllocateMemory(dev, &ai, NULL, &m));
	OK(vkBindImageMemory(dev, img, m, 0));
	VkImageViewCreateInfo vc = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, img, VK_IMAGE_VIEW_TYPE_2D, f, {0},
	                            {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	OK(vkCreateImageView(dev, &vc, NULL, view));
	qap_note_view(*view, &vc);
	return img;
}
static void barrier(VkCommandBuffer cb, VkImage i, VkImageLayout a, VkImageLayout b)
{
	const VkImageMemoryBarrier m = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT,
	                                VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, a, b, VK_QUEUE_FAMILY_IGNORED,
	                                VK_QUEUE_FAMILY_IGNORED, i, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &m);
}

int main(void)
{
	const VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "t", 0, "t", 0, VK_API_VERSION_1_1};
	const VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app};
	VkInstance inst;
	uint32_t n = 1;
	if (vkCreateInstance(&ic, NULL, &inst) != VK_SUCCESS || vkEnumeratePhysicalDevices(inst, &n, &phys) < 0 || !n)
		return 77;
	const float prio = 1;
	const VkDeviceQueueCreateInfo qc = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &prio};
	const VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0, 1, &qc};
	OK(vkCreateDevice(phys, &dc, NULL, &dev));
	VkQueue q;
	vkGetDeviceQueue(dev, 0, 0, &q);
	struct device d = {dev, vkGetDeviceProcAddr, vkCreateDescriptorSetLayout, vkCreatePipelineLayout, vkCreateRenderPass,
	                   vkCreateGraphicsPipelines, vkAllocateCommandBuffers};

	enum { W = 300, H = 700 }; // (two passes of 512 rows an eye)
	uint32_t eye[2], buf[2];
	q1_app_size(W, H, 1500, 1664, eye, buf);
	const VkImageUsageFlags su = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	const VkFormat fmt[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB};
	VkImageView sv[2][3], ov;
	VkImage src[2][3], out = image(buf[0], buf[1], VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &ov, false);

	VkCommandPoolCreateInfo pc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0};
	VkCommandPool pool;
	OK(vkCreateCommandPool(dev, &pc, NULL, &pool));
	VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 2};
	VkCommandBuffer cb[2];
	OK(vkAllocateCommandBuffers(dev, &ca, cb));
	const VkBufferCreateInfo bc = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, 4 * (VkDeviceSize)buf[0] * buf[1],
	                               VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
	VkBuffer b[3];
	uint8_t *p[3];
	for (int i = 0; i < 3; i++) {
		OK(vkCreateBuffer(dev, &bc, NULL, &b[i]));
		VkMemoryRequirements mr;
		vkGetBufferMemoryRequirements(dev, b[i], &mr);
		VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size,
		                           memory_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
		VkDeviceMemory m;
		OK(vkAllocateMemory(dev, &ai, NULL, &m));
		OK(vkBindBufferMemory(dev, b[i], m, 0));
		OK(vkMapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, (void **)&p[i]));
	}
	for (int e = 0; e < 2; e++)
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++) {
				uint8_t *t = p[e] + 4 * (y * W + x);
				t[0] = (uint8_t)(x * 255 / W), t[1] = (uint8_t)(y * 255 / H), t[2] = e ? 200 : 40, t[3] = 0; // (its alpha says nothing)
			}
	int failed = 0;
	for (int f = 0; f < 2; f++) {
		const VkImageLayout ro = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		const VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
		OK(vkBeginCommandBuffer(cb[0], &bi));
		VkDescriptorImageInfo ii[2][3];
		for (int e = 0; e < 2; e++)
			for (int s = 0; s < 3; s++) {
				src[e][s] = image(W, H, fmt[f], su, &sv[e][s], true);
				barrier(cb[0], src[e][s], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
				const VkBufferImageCopy c = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0}, {W, H, 1}};
				if (s == 1) // the one of the three that is asked for
					vkCmdCopyBufferToImage(cb[0], b[e], src[e][s], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
				barrier(cb[0], src[e][s], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, ro);
				ii[e][s] = (VkDescriptorImageInfo){VK_NULL_HANDLE, sv[e][s], ro};
			}
		OK(vkEndCommandBuffer(cb[0]));
		// found again by the sets that vrcompositor writes, one in one write and the other in three
		const VkDescriptorSet set[2] = {(VkDescriptorSet)(uintptr_t)(0x7000 + f * 64), (VkDescriptorSet)(uintptr_t)(0x7010 + f * 64)};
		VkWriteDescriptorSet w[4] = {0};
		for (int i = 0; i < 4; i++) {
			w[i].dstSet = set[i > 0];
			w[i].dstBinding = 9;
			w[i].dstArrayElement = i ? (uint32_t)i - 1 : 0;
			w[i].descriptorCount = i ? 1 : 3;
			w[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			w[i].pImageInfo = i ? &ii[1][i - 1] : ii[0];
		}
		qap_note_writes(4, w);
		struct qap_tex t[3], two[2];
		for (int e = 0; e < 2; e++) {
			qap_of_set(set[e], t);
			if (t[0].view != sv[e][0] || t[1].view != sv[e][1] || t[2].view != sv[e][2] || t[1].w != W || t[1].h != H)
				return printf("eye %d's pictures not found by their set\n", e), 1;
			two[e] = t[1];
		}
		const VkRenderPass rp = qap_pass(&d, dev);
		if (!rp)
			return printf("no copy\n"), 1;
		const VkFramebufferCreateInfo fc = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, rp, 1, &ov, buf[0], buf[1], 1};
		VkFramebuffer fb;
		OK(vkCreateFramebuffer(dev, &fc, NULL, &fb));
		const VkCommandBuffer copy = qap_record(&d, fb, buf[0], buf[1], eye, two, f == 1);
		if (!copy)
			return printf("not recorded\n"), 1;
		OK(vkBeginCommandBuffer(cb[1], &bi));
		const VkBufferImageCopy c = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0}, {buf[0], buf[1], 1}};
		vkCmdCopyImageToBuffer(cb[1], out, VK_IMAGE_LAYOUT_GENERAL, b[2], 1, &c);
		OK(vkEndCommandBuffer(cb[1]));
		const VkCommandBuffer all[3] = {cb[0], copy, cb[1]};
		const VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 3, all};
		OK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
		OK(vkDeviceWaitIdle(dev));
		int off = 0;
		for (int e = 0; e < 2; e++)
			for (int y = -Q1_APP_EDGE; y < H + Q1_APP_EDGE; y++)
				for (int x = 0; x < W; x++) {
					const uint8_t *g = p[2] + 4 * (((int)q1_app_row(e, H) + y) * (int)buf[0] + x);
					const uint8_t *s = p[e] + 4 * ((y < 0 ? 0 : y >= H ? H - 1 : y) * W + x);
					for (int k = 0; k < 3; k++)
						off += abs(g[k] - s[k]) > 1;
					off += g[3] != 255;
				}
		printf("%s: %d values off\n", f ? "linear light" : "sRGB values", off);
		failed |= off != 0;
	}
	qap_forget_view(sv[0][1]);
	struct qap_tex t[3];
	qap_of_set((VkDescriptorSet)(uintptr_t)0x7040, t);
	failed |= t[1].view != VK_NULL_HANDLE || t[0].view == VK_NULL_HANDLE; // a view that is gone is not read
	return failed;
}
