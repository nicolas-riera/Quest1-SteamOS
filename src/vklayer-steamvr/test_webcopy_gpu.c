// test_webcopy_gpu.c: a page copied as SteamVR's web helper has it copied, through the layer, on any Vulkan driver (Mesa's on a PC): each
// texture must hold the page's last picture, pixel for pixel. Built with the name "vrwebhelper" and run by tests/test_web_copy.py, without
// the layer and with it: the picture must be the same, the copies must not (the layer says what it did in its log).
//
// What it imitates (vrwebhelper and vrclient of SteamVR 2.19.3, as traced on the headset on 2026-12-24): two pages, each a linear image that the
// CPU writes, the rows of each place that changed one after the other; a page's picture is copied into the next of its two textures, which have
// all their mip levels, between a barrier and one that gives the texture to vrcompositor; the submission signals two semaphores. As
// vrcompositor, the check waits for a semaphore, not for the fence. Exits 77 without a driver.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define PAGES 2
#define TEXTURES 2
#define MOST_W 2400
#define MOST_H 2048
static const uint32_t width[PAGES] = {1860, 2400}, height[PAGES] = {2048, 1350};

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
static VkQueue queue;
static VkCommandPool pool;
#define DEV(name) ((PFN_##name)vkGetDeviceProcAddr(dev, #name))

static VkDeviceMemory memory(VkMemoryRequirements mr, VkMemoryPropertyFlags want)
{
	VkPhysicalDeviceMemoryProperties p;
	vkGetPhysicalDeviceMemoryProperties(phys, &p);
	uint32_t i = 0;
	while (i < p.memoryTypeCount && !((mr.memoryTypeBits >> i & 1) && (p.memoryTypes[i].propertyFlags & want) == want))
		i++;
	VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, i};
	VkDeviceMemory m;
	OK(DEV(vkAllocateMemory)(dev, &ai, NULL, &m));
	return m;
}

static VkImage image(VkImageTiling tiling, uint32_t w, uint32_t h, VkMemoryPropertyFlags want, VkDeviceMemory *mem)
{
	const VkFormat formats[2] = {VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_B8G8R8A8_UNORM};
	const VkImageFormatListCreateInfo fl = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO, NULL, 2, formats};
	const int linear = tiling == VK_IMAGE_TILING_LINEAR;
	VkImageCreateInfo ci = {0};
	ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	ci.pNext = linear ? NULL : &fl;
	ci.flags = linear ? 0 : VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
	ci.imageType = VK_IMAGE_TYPE_2D;
	ci.format = VK_FORMAT_B8G8R8A8_SRGB;
	ci.extent = (VkExtent3D){w, h, 1};
	ci.mipLevels = linear ? 1 : 11;
	ci.arrayLayers = 1;
	ci.samples = VK_SAMPLE_COUNT_1_BIT;
	ci.tiling = tiling;
	ci.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	VkImage img;
	OK(DEV(vkCreateImage)(dev, &ci, NULL, &img));
	VkMemoryRequirements mr;
	DEV(vkGetImageMemoryRequirements)(dev, img, &mr);
	*mem = memory(mr, want);
	OK(DEV(vkBindImageMemory)(dev, img, *mem, 0));
	return img;
}

static uint32_t page[PAGES][MOST_H][MOST_W]; //!< what the pages show

int main(int argc, char **argv)
{
	const int pictures = argc > 1 ? atoi(argv[1]) : 40;
	const int forget = argc > 2; // the barrier before a copy says that the texture's contents are not needed, as a whole copy may
	VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "t", 1, "t", 1, VK_API_VERSION_1_1};
	VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app, 0, NULL, 0, NULL};
	VkInstance inst;
	if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS)
		return 77;
	uint32_t n = 1;
	if (vkEnumeratePhysicalDevices(inst, &n, &phys) < 0 || !n)
		return 77;
	const float one = 1;
	VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &one};
	const char *exts[] = {VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME, VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME};
	VkPhysicalDeviceTimelineSemaphoreFeatures tf = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES, NULL, VK_TRUE};
	VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &tf, 0, 1, &qci, 0, NULL, 2, exts, NULL};
	OK(vkCreateDevice(phys, &dci, NULL, &dev));
	DEV(vkGetDeviceQueue)(dev, 0, 0, &queue);
	VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0};
	OK(DEV(vkCreateCommandPool)(dev, &pci, NULL, &pool));

	VkDeviceMemory page_mem[PAGES], back_mem, m;
	VkImage src[PAGES], tex[PAGES][TEXTURES];
	VkSubresourceLayout lay[PAGES];
	const VkImageSubresource sub = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
	for (int g = 0; g < PAGES; g++) {
		src[g] = image(VK_IMAGE_TILING_LINEAR, width[g], height[g], VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		               &page_mem[g]);
		DEV(vkGetImageSubresourceLayout)(dev, src[g], &sub, &lay[g]);
		for (int i = 0; i < TEXTURES; i++)
			tex[g][i] = image(VK_IMAGE_TILING_OPTIMAL, width[g], height[g], 0, &m);
	}
	VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, (VkDeviceSize)MOST_W * MOST_H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
	                          VK_SHARING_MODE_EXCLUSIVE, 0, NULL};
	VkBuffer back;
	OK(DEV(vkCreateBuffer)(dev, &bci, NULL, &back));
	VkMemoryRequirements mr;
	DEV(vkGetBufferMemoryRequirements)(dev, back, &mr);
	back_mem = memory(mr, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	OK(DEV(vkBindBufferMemory)(dev, back, back_mem, 0));
	void *seen_at;
	OK(DEV(vkMapMemory)(dev, back_mem, 0, VK_WHOLE_SIZE, 0, &seen_at));
	const uint32_t *seen = seen_at;

	VkCommandBuffer cb[2];
	VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 2};
	OK(DEV(vkAllocateCommandBuffers)(dev, &cai, cb));
	VkFence fence, read_fence;
	VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, 0};
	OK(DEV(vkCreateFence)(dev, &fci, NULL, &fence));
	OK(DEV(vkCreateFence)(dev, &fci, NULL, &read_fence));
	VkSemaphore sem[2];
	VkSemaphoreTypeCreateInfo ti = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, NULL, VK_SEMAPHORE_TYPE_TIMELINE, 0};
	VkSemaphoreCreateInfo sci = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &ti, 0};
	OK(DEV(vkCreateSemaphore)(dev, &sci, NULL, &sem[0]));
	OK(DEV(vkCreateSemaphore)(dev, &sci, NULL, &sem[1]));
	const VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, 0, NULL};
	const VkImageSubresourceLayers layer = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	const VkPipelineStageFlags use = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
	                                 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	const VkAccessFlags any = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
	const uint32_t outside = VK_QUEUE_FAMILY_EXTERNAL;

	srand(3);
	int drawn[PAGES] = {0};
	for (int k = 0; k < pictures; k++) {
		const int g = k > 2 && rand() % 4 == 0; // mostly the first page
		const int W = (int)width[g], H = (int)height[g], first = !drawn[g];
		// the page changes: whole at first, then a place or two, sometimes none
		for (int places = first ? 1 : rand() % 3; places > 0; places--) {
			const int x = first ? 0 : rand() % (W - 8), y = first ? 0 : rand() % (H - 8);
			const int w = first ? W : 1 + rand() % (rand() % 4 ? 300 : W - x), h = first ? H : 1 + rand() % (rand() % 4 ? 200 : H - y);
			const int x1 = x + w < W ? x + w : W, y1 = y + h < H ? y + h : H;
			for (int r = y; r < y1; r++)
				for (int c = x; c < x1; c++)
					page[g][r][c] = (uint32_t)rand() * 2654435761u;
			void *at;
			OK(DEV(vkMapMemory)(dev, page_mem[g], 0, VK_WHOLE_SIZE, 0, &at));
			for (int r = y; r < y1; r++)
				memcpy((char *)at + lay[g].offset + (size_t)r * lay[g].rowPitch + (size_t)x * 4, &page[g][r][x], (size_t)(x1 - x) * 4);
			DEV(vkUnmapMemory)(dev, page_mem[g]);
		}
		const int turn = drawn[g]++;
		VkImage dst = tex[g][turn % TEXTURES];
		const VkImageLayout all = VK_IMAGE_LAYOUT_GENERAL;
		const VkImageSubresourceRange levels = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 11, 0, 1};
		// new; or back from vrcompositor, as it left it
		VkImageMemoryBarrier take = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, any, VK_IMAGE_LAYOUT_UNDEFINED, all, 0, 0, dst, levels};
		if (turn >= TEXTURES && !forget) {
			take.oldLayout = all;
			take.srcQueueFamilyIndex = outside;
		}
		VkImageMemoryBarrier give = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT, any, all, all, 0, outside, dst, levels};
		OK(DEV(vkBeginCommandBuffer)(cb[0], &begin));
		DEV(vkCmdPipelineBarrier)(cb[0], turn < TEXTURES ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : use, use, 0, 0, NULL, 0, NULL, 1, &take);
		const VkImageCopy whole = {layer, {0, 0, 0}, layer, {0, 0, 0}, {width[g], height[g], 1}};
		DEV(vkCmdCopyImage)(cb[0], src[g], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, all, 1, &whole);
		DEV(vkCmdPipelineBarrier)(cb[0], use, use, 0, 0, NULL, 0, NULL, 1, &give);
		OK(DEV(vkEndCommandBuffer)(cb[0]));
		const uint64_t value[2] = {(uint64_t)k + 1, (uint64_t)k + 1};
		VkTimelineSemaphoreSubmitInfo tl = {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, NULL, 0, NULL, 2, value};
		VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, &tl, 0, NULL, NULL, 1, &cb[0], 2, sem};
		OK(DEV(vkQueueSubmit)(queue, 1, &si, fence));

		// what the texture holds, once a semaphore says that it is there
		VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, NULL, 0, 1, &sem[k % 2], value};
		OK(DEV(vkWaitSemaphoresKHR)(dev, &wi, 20000000000ull));
		OK(DEV(vkBeginCommandBuffer)(cb[1], &begin));
		const VkBufferImageCopy out = {0, 0, 0, layer, {0, 0, 0}, {width[g], height[g], 1}};
		DEV(vkCmdCopyImageToBuffer)(cb[1], dst, all, back, 1, &out);
		OK(DEV(vkEndCommandBuffer)(cb[1]));
		VkSubmitInfo rb = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cb[1], 0, NULL};
		OK(DEV(vkQueueSubmit)(queue, 1, &rb, read_fence));
		OK(DEV(vkWaitForFences)(dev, 1, &read_fence, VK_TRUE, 20000000000ull));
		OK(DEV(vkResetFences)(dev, 1, &read_fence));
		OK(DEV(vkWaitForFences)(dev, 1, &fence, VK_TRUE, 20000000000ull));
		OK(DEV(vkResetFences)(dev, 1, &fence));
		long wrong = 0;
		for (int r = 0; r < H; r++)
			for (int c = 0; c < W; c++)
				wrong += seen[(size_t)r * width[g] + (size_t)c] != page[g][r][c];
		if (wrong) {
			printf("picture %d: %ld pixels are not the page's\n", k, wrong);
			return 1;
		}
	}
	OK(DEV(vkDeviceWaitIdle)(dev));
	((PFN_vkDestroyDevice)vkGetInstanceProcAddr(inst, "vkDestroyDevice"))(dev, NULL);
	printf("ok: %d pictures\n", pictures);
	return 0;
}
