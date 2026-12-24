// test_webcopy_gpu.c: a page copied as SteamVR's web helper has it copied, through the layer, on any Vulkan driver (Mesa's on a PC): each
// texture must hold the page's last picture, pixel for pixel. Built with the name "vrwebhelper" and run by tests/test_web_copy.py, without
// the layer and with it: the picture must be the same, the copies must not (the layer says what it did in its log).
//
// What it imitates (vrwebhelper and vrclient of SteamVR 2.19.3): the page is a linear image that the CPU writes, the rows of each place that
// changed one after the other; each picture is copied into the next one of the textures shared with vrcompositor. Exits 77 without a driver.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define W 1860
#define H 2048
#define TEXTURES 3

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

static VkImage image(VkImageTiling tiling, VkImageUsageFlags usage, VkImageLayout first, VkMemoryPropertyFlags want, VkDeviceMemory *mem)
{
	VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	ci.imageType = VK_IMAGE_TYPE_2D;
	ci.format = VK_FORMAT_B8G8R8A8_SRGB;
	ci.extent = (VkExtent3D){W, H, 1};
	ci.mipLevels = ci.arrayLayers = 1;
	ci.samples = VK_SAMPLE_COUNT_1_BIT;
	ci.tiling = tiling;
	ci.usage = usage;
	ci.initialLayout = first;
	VkImage img;
	OK(DEV(vkCreateImage)(dev, &ci, NULL, &img));
	VkMemoryRequirements mr;
	DEV(vkGetImageMemoryRequirements)(dev, img, &mr);
	*mem = memory(mr, want);
	OK(DEV(vkBindImageMemory)(dev, img, *mem, 0));
	return img;
}

static VkImageMemoryBarrier to(VkImage img, VkImageLayout a, VkImageLayout b, VkAccessFlags sa, VkAccessFlags da)
{
	return (VkImageMemoryBarrier){VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, sa, da, a, b, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED,
	                              img, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
}

static uint32_t page[H][W]; //!< what the page shows

int main(int argc, char **argv)
{
	const int pictures = argc > 1 ? atoi(argv[1]) : 40;
	const int forget = argc > 2; // the barrier before a copy says that the texture's contents are not needed, as a whole copy may
	VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
	app.apiVersion = VK_API_VERSION_1_1;
	VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app, 0, NULL, 0, NULL};
	VkInstance inst;
	if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS)
		return 77;
	uint32_t n = 1;
	if (vkEnumeratePhysicalDevices(inst, &n, &phys) < 0 || !n)
		return 77;
	const float one = 1;
	VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &one};
	VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0, 1, &qci, 0, NULL, 0, NULL, NULL};
	OK(vkCreateDevice(phys, &dci, NULL, &dev));
	DEV(vkGetDeviceQueue)(dev, 0, 0, &queue);
	VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0};
	OK(DEV(vkCreateCommandPool)(dev, &pci, NULL, &pool));

	VkDeviceMemory page_mem, tex_mem[TEXTURES], back_mem;
	VkImage src = image(VK_IMAGE_TILING_LINEAR, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_LAYOUT_PREINITIALIZED,
	                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &page_mem);
	const VkImageSubresource sub = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
	VkSubresourceLayout lay;
	DEV(vkGetImageSubresourceLayout)(dev, src, &sub, &lay);
	VkImage tex[TEXTURES];
	for (int i = 0; i < TEXTURES; i++)
		tex[i] = image(VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
		               VK_IMAGE_LAYOUT_UNDEFINED, 0, &tex_mem[i]);
	VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, (VkDeviceSize)W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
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
	VkFence fence;
	VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, 0};
	OK(DEV(vkCreateFence)(dev, &fci, NULL, &fence));
	const VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL};
	const VkImageSubresourceLayers layer = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};

	srand(3);
	for (int k = 0; k < pictures; k++) {
		// the page changes: whole at first, then a place or two, sometimes none
		for (int places = k ? rand() % 3 : 1; places > 0; places--) {
			const int x = k ? rand() % (W - 8) : 0, y = k ? rand() % (H - 8) : 0;
			const int w = k ? 1 + rand() % (rand() % 4 ? 300 : W - x) : W, h = k ? 1 + rand() % (rand() % 4 ? 200 : H - y) : H;
			const int x1 = x + w < W ? x + w : W, y1 = y + h < H ? y + h : H;
			for (int r = y; r < y1; r++)
				for (int c = x; c < x1; c++)
					page[r][c] = (uint32_t)rand() * 2654435761u;
			void *at;
			OK(DEV(vkMapMemory)(dev, page_mem, 0, VK_WHOLE_SIZE, 0, &at));
			for (int r = y; r < y1; r++)
				memcpy((char *)at + lay.offset + (size_t)r * lay.rowPitch + (size_t)x * 4, &page[r][x], (size_t)(x1 - x) * 4);
			DEV(vkUnmapMemory)(dev, page_mem);
		}
		VkImage dst = tex[k % TEXTURES];
		const VkImageLayout read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, a = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		                    b = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		OK(DEV(vkBeginCommandBuffer)(cb[0], &begin));
		VkImageMemoryBarrier in[2] = {
		    to(src, k ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_PREINITIALIZED, a, VK_ACCESS_HOST_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
		    to(dst, k < TEXTURES || forget ? VK_IMAGE_LAYOUT_UNDEFINED : read, b, 0, VK_ACCESS_TRANSFER_WRITE_BIT)};
		DEV(vkCmdPipelineBarrier)(cb[0], VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
		                          NULL, 0, NULL, 2, in);
		const VkImageCopy whole = {layer, {0, 0, 0}, layer, {0, 0, 0}, {W, H, 1}};
		DEV(vkCmdCopyImage)(cb[0], src, a, dst, b, 1, &whole);
		VkImageMemoryBarrier out[2] = {to(src, a, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_HOST_WRITE_BIT),
		                               to(dst, b, read, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT)};
		DEV(vkCmdPipelineBarrier)(cb[0], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 2, out);
		OK(DEV(vkEndCommandBuffer)(cb[0]));
		VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cb[0], 0, NULL};
		OK(DEV(vkQueueSubmit)(queue, 1, &si, fence));
		OK(DEV(vkWaitForFences)(dev, 1, &fence, VK_TRUE, 20000000000ull));
		OK(DEV(vkResetFences)(dev, 1, &fence));

		// what the texture holds
		OK(DEV(vkBeginCommandBuffer)(cb[1], &begin));
		VkImageMemoryBarrier rb[2] = {to(dst, read, a, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT), to(dst, a, read, 0, 0)};
		DEV(vkCmdPipelineBarrier)(cb[1], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &rb[0]);
		const VkBufferImageCopy all = {0, 0, 0, layer, {0, 0, 0}, {W, H, 1}};
		DEV(vkCmdCopyImageToBuffer)(cb[1], dst, a, back, 1, &all);
		DEV(vkCmdPipelineBarrier)(cb[1], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &rb[1]);
		OK(DEV(vkEndCommandBuffer)(cb[1]));
		si.pCommandBuffers = &cb[1];
		OK(DEV(vkQueueSubmit)(queue, 1, &si, fence));
		OK(DEV(vkWaitForFences)(dev, 1, &fence, VK_TRUE, 20000000000ull));
		OK(DEV(vkResetFences)(dev, 1, &fence));
		long wrong = 0;
		for (int r = 0; r < H; r++)
			for (int c = 0; c < W; c++)
				wrong += seen[(size_t)r * W + c] != page[r][c];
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
