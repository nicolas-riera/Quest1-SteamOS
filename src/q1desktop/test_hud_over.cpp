// hud_over.h: the performance overlay in the window's picture, on the CPU and on the GPU (Mesa's software one will do; without one only the first).
#include <stdio.h>
#if !defined(__linux__) || !__has_include(<vulkan/vulkan.h>)
int main() { return printf("no Vulkan headers here: skipped\n"), 0; }
#else
#include "hud_over.h"

#include <dlfcn.h>
#include <stdlib.h>

#define CHECK(c) do { if (!(c)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static const int W = 64, H = 48;
static uint32_t At(const std::vector<uint32_t> &p, int x, int y) { return p[(size_t)y * W + x]; }
static bool Near(uint32_t a, uint32_t b)
{
	for (int k = 0; k < 32; k += 8)
		if (abs((int)(a >> k & 255) - (int)(b >> k & 255)) > 1)
			return false;
	return true;
}

#define VK(f) const auto f = (PFN_vk##f)gipa(inst, "vk" #f)

//! What HudGpu makes of `game`, in these parts; empty: no Vulkan here
static std::vector<uint32_t> Gpu(const std::vector<uint32_t> &game, const HudPicture &hud, const std::vector<HudPart> &parts)
{
	void *lib = dlopen("libvulkan.so.1", RTLD_NOW);
	const auto gipa = lib ? (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr") : nullptr;
	if (!gipa)
		return {};
	VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO};
	ai.apiVersion = VK_API_VERSION_1_1;
	VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	ii.pApplicationInfo = &ai;
	VkInstance inst = VK_NULL_HANDLE;
	if (((PFN_vkCreateInstance)gipa(nullptr, "vkCreateInstance"))(&ii, nullptr, &inst) != VK_SUCCESS)
		return {};
	VK(EnumeratePhysicalDevices); VK(GetPhysicalDeviceQueueFamilyProperties); VK(GetPhysicalDeviceMemoryProperties); VK(CreateDevice); VK(GetDeviceQueue);
	VK(CreateImage); VK(GetImageMemoryRequirements); VK(BindImageMemory); VK(CreateBuffer); VK(GetBufferMemoryRequirements); VK(BindBufferMemory);
	VK(AllocateMemory); VK(MapMemory); VK(CreateCommandPool); VK(AllocateCommandBuffers); VK(BeginCommandBuffer); VK(EndCommandBuffer);
	VK(CmdPipelineBarrier); VK(CmdCopyBufferToImage); VK(CmdCopyImageToBuffer); VK(QueueSubmit); VK(QueueWaitIdle);
	uint32_t n = 1;
	VkPhysicalDevice phys = VK_NULL_HANDLE;
	EnumeratePhysicalDevices(inst, &n, &phys);
	if (!phys)
		return {};
	uint32_t nq = 0, fam = 0;
	GetPhysicalDeviceQueueFamilyProperties(phys, &nq, nullptr);
	std::vector<VkQueueFamilyProperties> qf(nq);
	GetPhysicalDeviceQueueFamilyProperties(phys, &nq, qf.data());
	while (fam < nq && !(qf[fam].queueFlags & VK_QUEUE_GRAPHICS_BIT))
		fam++;
	if (fam == nq)
		return {};
	const float prio = 1;
	VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
	qi.queueFamilyIndex = fam, qi.queueCount = 1, qi.pQueuePriorities = &prio;
	VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	di.queueCreateInfoCount = 1, di.pQueueCreateInfos = &qi;
	VkDevice dev;
	CHECK(CreateDevice(phys, &di, nullptr, &dev) == VK_SUCCESS);
	VkQueue q;
	GetDeviceQueue(dev, fam, 0, &q);
	VkPhysicalDeviceMemoryProperties mp;
	GetPhysicalDeviceMemoryProperties(phys, &mp);
	auto alloc = [&](const VkMemoryRequirements &mr, VkMemoryPropertyFlags want) {
		VkMemoryAllocateInfo mi{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
		mi.allocationSize = mr.size;
		while (!((mr.memoryTypeBits & 1u << mi.memoryTypeIndex) && (mp.memoryTypes[mi.memoryTypeIndex].propertyFlags & want) == want))
			CHECK(++mi.memoryTypeIndex < mp.memoryTypeCount);
		VkDeviceMemory m;
		CHECK(AllocateMemory(dev, &mi, nullptr, &m) == VK_SUCCESS);
		return m;
	};
	VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; // as q1apps has it
	ci.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
	ci.imageType = VK_IMAGE_TYPE_2D;
	ci.format = VK_FORMAT_B8G8R8A8_UNORM;
	ci.extent = {W, H, 1};
	ci.mipLevels = ci.arrayLayers = 1;
	ci.samples = VK_SAMPLE_COUNT_1_BIT;
	ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	VkImage img;
	CHECK(CreateImage(dev, &ci, nullptr, &img) == VK_SUCCESS);
	VkMemoryRequirements mr;
	GetImageMemoryRequirements(dev, img, &mr);
	CHECK(BindImageMemory(dev, img, alloc(mr, 0), 0) == VK_SUCCESS);
	VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	bi.size = W * H * 4;
	bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	VkBuffer buf;
	CHECK(CreateBuffer(dev, &bi, nullptr, &buf) == VK_SUCCESS);
	GetBufferMemoryRequirements(dev, buf, &mr);
	const VkDeviceMemory bm = alloc(mr, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	CHECK(BindBufferMemory(dev, buf, bm, 0) == VK_SUCCESS);
	void *map;
	CHECK(MapMemory(dev, bm, 0, VK_WHOLE_SIZE, 0, &map) == VK_SUCCESS);
	VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	pi.queueFamilyIndex = fam;
	VkCommandPool pool;
	CHECK(CreateCommandPool(dev, &pi, nullptr, &pool) == VK_SUCCESS);
	VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	ca.commandPool = pool, ca.commandBufferCount = 1;
	VkCommandBuffer cmd;
	CHECK(AllocateCommandBuffers(dev, &ca, &cmd) == VK_SUCCESS);
	const VkBufferImageCopy whole = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {W, H, 1}};
	auto run = [&](bool in) {
		VkCommandBufferBeginInfo b{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
		BeginCommandBuffer(cmd, &b);
		if (in) {
			VkImageMemoryBarrier m{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
			m.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			m.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, m.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			m.srcQueueFamilyIndex = m.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			m.image = img;
			m.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
			CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &m);
			CmdCopyBufferToImage(cmd, buf, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &whole);
			m.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, m.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			m.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, m.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &m);
		} else {
			CmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &whole);
		}
		EndCommandBuffer(cmd);
		VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
		si.commandBufferCount = 1, si.pCommandBuffers = &cmd;
		CHECK(QueueSubmit(q, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS);
		if (!in)
			QueueWaitIdle(q);
	};
	HudGpu gpu;
	std::vector<uint32_t> out((size_t)W * H);
	for (int i = 0; i < 3; i++) { // the application's own picture comes again before each: the same each time
		memcpy(map, game.data(), out.size() * 4);
		run(true);
		CHECK(gpu.Draw(inst, gipa, phys, dev, fam, q, img, ci.format, W, H, hud, parts));
		QueueWaitIdle(q);
		if (i == 1)
			gpu.Forget(img);
		run(false);
		if (i)
			CHECK(!memcmp(out.data(), map, out.size() * 4));
		memcpy(out.data(), map, out.size() * 4);
	}
	return out;
}

int main()
{
	std::vector<uint32_t> game((size_t)W * H), text(20 * 10);
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			game[(size_t)y * W + x] = 0xff000000u | (uint32_t)(x * 4) << 16 | (uint32_t)(y * 5) << 8 | 40; // red across, green down
	for (int i = 0; i < 200; i++)
		text[i] = i % 20 < 5 ? 0xffffffffu : i % 20 < 10 ? 0x80000000u : i % 20 < 15 ? 0xff0000ffu : 0; // white, half black, blue, nothing
	const HudPicture hud = {text.data(), 10, 8, 20, 10};

	std::vector<uint32_t> cpu = game;
	HudOver((uint8_t *)cpu.data(), W, hud, {0, 0, W, H});
	CHECK(At(cpu, 10, 8) == 0xffffffffu && At(cpu, 14, 17) == 0xffffffffu);
	CHECK(Near(At(cpu, 17, 10), 0xff000000u | (17 * 4 / 2) << 16 | (10 * 5 / 2) << 8 | 20)); // the game through its dark
	CHECK(At(cpu, 22, 10) == 0xff0000ffu && At(cpu, 27, 10) == At(game, 27, 10));
	CHECK(At(cpu, 9, 8) == At(game, 9, 8) && At(cpu, 30, 8) == At(game, 30, 8) && At(cpu, 10, 7) == At(game, 10, 7) && At(cpu, 10, 18) == At(game, 10, 18));

	std::vector<uint32_t> part = game; // only what was made again
	HudOver((uint8_t *)part.data(), W, hud, {12, 0, 16, 10});
	CHECK(At(part, 11, 8) == At(game, 11, 8) && At(part, 12, 9) == At(cpu, 12, 9) && At(part, 15, 9) == At(cpu, 15, 9) && At(part, 12, 10) == At(game, 12, 10));

	const std::vector<uint32_t> gpu = Gpu(game, hud, {{0, 0, 16, H}, {16, 0, W, H}}); // two windows' parts, side by side
	if (gpu.empty())
		return printf("no Vulkan device: only the CPU's was tried\n"), 0;
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			if (!Near(At(gpu, x, y), At(cpu, x, y)))
				return printf("%d, %d: %08x, not %08x\n", x, y, At(gpu, x, y), At(cpu, x, y)), 1;
	const std::vector<uint32_t> edge = Gpu(game, {text.data(), W - 8, H - 4, 20, 10}, {{0, 0, W, H}}); // over the window's edge
	CHECK(At(edge, W - 1, H - 1) == At(cpu, 17, 9) || (At(edge, W - 8, H - 1) == 0xffffffffu && At(edge, W - 9, H - 1) == At(game, W - 9, H - 1)));
	printf("ok, on the GPU too\n");
	return 0;
}
#endif
