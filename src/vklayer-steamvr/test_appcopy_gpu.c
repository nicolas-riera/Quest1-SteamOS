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
static bool qs_enabled(void) { return true; }
static _Atomic uint64_t qs_app_ns;
static bool qs_pictured(void) { return true; }
static bool qs_streaming(void) { return false; }
static uint64_t now_ns(void) { return 1; }
#define LOG(...) printf(__VA_ARGS__)
static pthread_mutex_t rm_lock = PTHREAD_MUTEX_INITIALIZER; // (a set as quest1_rpmerge.c keeps it)
static struct rm_set
{
	VkDescriptorImageInfo app[3];
} sets[8];
static struct rm_set *rm_set_find(VkDescriptorSet s) { return s ? &sets[(uintptr_t)s - 1] : NULL; }
#include "quest1_app_done.h"
#include "quest1_veil.h"
static struct q1_veil qs_veil;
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
static VkImage image(uint32_t w, uint32_t h, VkFormat f, VkImageUsageFlags u, VkImageView *view)
{
	const VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, f, {w, h, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT,
	                        VK_IMAGE_TILING_OPTIMAL, u};
	VkImage img;
	OK(vkCreateImage(dev, &ci, NULL, &img));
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

//! c in linear light behind black of an alpha of a: what Monado makes of an eye's veil over it
static double veiled(double c, double a)
{
	const double l = (1 - a) * (c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4));
	return l <= 0.0031308 ? l * 12.92 : 1.055 * pow(l, 1 / 2.4) - 0.055;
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
	VkImage src[2][3], out = image(buf[0], buf[1], VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &ov);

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
	for (int g = 0; g < 4; g++) { // sRGB values and linear light, then both behind SteamVR's menu
		const int f = g & 1;
		const float veil = g > 1 ? 0.58f : 0;
		q1_veil_asked(&qs_veil, veil, now_ns());
		const VkImageLayout ro = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		const VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
		OK(vkBeginCommandBuffer(cb[0], &bi));
		VkDescriptorImageInfo ii[2][3];
		for (int e = 0; e < 2; e++)
			for (int s = 0; s < 3; s++) {
				src[e][s] = image(W, H, fmt[f], su, &sv[e][s]);
				barrier(cb[0], src[e][s], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
				const VkBufferImageCopy c = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0}, {W, H, 1}};
				if (s == 1) // the one of the three that is asked for
					vkCmdCopyBufferToImage(cb[0], b[e], src[e][s], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
				barrier(cb[0], src[e][s], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, ro);
				ii[e][s] = (VkDescriptorImageInfo){VK_NULL_HANDLE, sv[e][s], ro};
			}
		OK(vkEndCommandBuffer(cb[0]));
		struct qap_tex two[2];
		for (int e = 0; e < 2; e++) {
			const VkDescriptorSet set = (VkDescriptorSet)(uintptr_t)(1 + 2 * g + e);
			memcpy(sets[2 * g + e].app, ii[e], sizeof(ii[e]));
			for (uint32_t k = 0; k < 3; k++) {
				const struct qap_tex t = qap_of_set(set, k);
				if (t.view != sv[e][k] || t.w != W || t.h != H || t.layout != ro)
					return printf("eye %d's picture %u not found by its set\n", e, k), 1;
			}
			two[e] = qap_of_set(set, 1);
		}
		const VkRenderPass rp = qap_pass(&d, dev);
		if (!rp)
			return printf("no copy\n"), 1;
		const VkFramebufferCreateInfo fc = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, rp, 1, &ov, buf[0], buf[1], 1};
		VkFramebuffer fb;
		OK(vkCreateFramebuffer(dev, &fc, NULL, &fb));
		const VkCommandBuffer copy = qap_record(&d, fb, buf[0], buf[1], eye, two, f == 1, NULL);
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
					const uint8_t *o = p[2] + 4 * (((int)q1_app_row(e, H) + y) * (int)buf[0] + x);
					const uint8_t *s = p[e] + 4 * ((y < 0 ? 0 : y >= H ? H - 1 : y) * W + x);
					for (int k = 0; k < 3; k++)
						off += fabs(o[k] - 255 * veiled(s[k] / 255.0, veil)) > 1.5;
					off += o[3] != 255;
				}
		printf("%s%s: %d values off\n", f ? "linear light" : "sRGB values", veil > 0 ? ", behind the menu" : "", off);
		failed |= off != 0;
	}
	const VkDescriptorSet last = (VkDescriptorSet)(uintptr_t)7;
	qap_forget_view(sv[0][1]);
	failed |= qap_of_set(last, 1).view != VK_NULL_HANDLE || qap_of_set(last, 0).view == VK_NULL_HANDLE; // a view that is gone is not read
	failed |= qap_of_set(last, 3).view != VK_NULL_HANDLE || qap_of_set(VK_NULL_HANDLE, 0).view != VK_NULL_HANDLE;
	return failed;
}
