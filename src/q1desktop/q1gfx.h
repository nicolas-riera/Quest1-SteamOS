// q1gfx.h: a picture that a program of ours draws on the CPU, shown as a SteamVR overlay's texture: Vulkan on the Adreno (loaded at run
// time) and one image for each overlay, used again for every picture (only the rows that changed are copied). For q1desktop and q1apps
// (q1overlay.h) and for the performance overlay (src/q1perfhud).
//
// Not SetOverlayFromFile or SetOverlayRaw for what changes all the time: SteamVR 2.19.3 keeps every picture given that way, for as long as it
// runs, the overlay destroyed or not (docs/passthrough.md, 2026-12-29).
#pragma once
#include <openvr.h>
// Vulkan is loaded at run time (the Adreno blob through libhybris exports only the loader entry points)
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <dlfcn.h>

#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

using namespace vr;

static const char *g_prog = "q1overlay"; // log prefix, set by main
static bool g_debug;
static double g_changed_rows, g_cpu_s; // debug statistics: rows really uploaded, CPU copy time
#define DBG(...) do { if (g_debug) { fprintf(stderr, "%s: ", g_prog); fprintf(stderr, __VA_ARGS__); } } while (0)

static void die(const char *what)
{
	fprintf(stderr, "%s: %s\n", g_prog, what);
	exit(1);
}

static double now_s()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

// --- Vulkan: sampled images, refreshed from a mapped staging buffer ------------------------------------------

#define VK_GLOBAL_FNS(X) X(vkCreateInstance)
#define VK_INSTANCE_FNS(X) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceQueueFamilyProperties) \
	X(vkGetPhysicalDeviceMemoryProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr) X(vkEnumerateDeviceExtensionProperties)
#define VK_DEVICE_FNS(X) X(vkGetDeviceQueue) X(vkCreateImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) \
	X(vkBindImageMemory) X(vkCreateBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkMapMemory) \
	X(vkCreateCommandPool) X(vkAllocateCommandBuffers) X(vkCreateFence) X(vkBeginCommandBuffer) \
	X(vkCmdPipelineBarrier) X(vkCmdCopyBufferToImage) X(vkEndCommandBuffer) X(vkQueueSubmit) X(vkWaitForFences) \
	X(vkResetFences) X(vkDestroyImage) X(vkFreeMemory) X(vkCmdClearColorImage) X(vkCmdCopyImage)
#define VK_DECLARE(f) static PFN_##f f;
VK_GLOBAL_FNS(VK_DECLARE)
VK_INSTANCE_FNS(VK_DECLARE)
VK_DEVICE_FNS(VK_DECLARE)
static PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;

static void vk_load_global()
{
	void *lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
	if (!lib || !(vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr")))
		die("cannot load libvulkan.so.1");
#define VK_LOAD_GLOBAL(f) if (!(f = (PFN_##f)vkGetInstanceProcAddr(VK_NULL_HANDLE, #f))) die("missing " #f);
	VK_GLOBAL_FNS(VK_LOAD_GLOBAL)
}

static void vk_load_instance(VkInstance i)
{
#define VK_LOAD_INSTANCE(f) if (!(f = (PFN_##f)vkGetInstanceProcAddr(i, #f))) die("missing " #f);
	VK_INSTANCE_FNS(VK_LOAD_INSTANCE)
}

static void vk_load_device(VkDevice d)
{
#define VK_LOAD_DEVICE(f) if (!(f = (PFN_##f)vkGetDeviceProcAddr(d, #f))) die("missing " #f);
	VK_DEVICE_FNS(VK_LOAD_DEVICE)
}

//! The device, and one staging buffer shared by every surface (uploads are synchronous).
struct Gfx {
	VkInstance instance = VK_NULL_HANDLE;
	VkPhysicalDevice phys = VK_NULL_HANDLE;
	VkDevice device = VK_NULL_HANDLE;
	VkQueue queue = VK_NULL_HANDLE;
	uint32_t family = 0;
	VkBuffer staging = VK_NULL_HANDLE;
	VkDeviceMemory staging_mem = VK_NULL_HANDLE;
	uint8_t *staging_map = nullptr;
	VkCommandPool pool = VK_NULL_HANDLE;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	bool external_fd = false; //!< VK_KHR_external_memory_fd on: buffers of other processes (upload_direct)
	VkCommandBuffer dcmd = VK_NULL_HANDLE; //!< upload_direct's, not waited for at once
	VkFence dfence = VK_NULL_HANDLE;
	bool dbusy = false;
};

//! One overlay's image: what was uploaded last (shadow), to copy only the rows that changed.
struct Surface {
	VkImage image = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
	uint32_t width = 0, height = 0;
	bool first = true;
	bool see_through = false; //!< its alpha is the picture's; otherwise it is opaque, whatever X left there
	std::vector<uint8_t> shadow;
};

static std::vector<std::string> split(const std::string &s)
{
	std::vector<std::string> v;
	std::istringstream in(s);
	for (std::string w; in >> w;)
		v.push_back(w);
	return v;
}

static uint32_t mem_type(VkPhysicalDevice phys, uint32_t bits, VkMemoryPropertyFlags want)
{
	VkPhysicalDeviceMemoryProperties p;
	vkGetPhysicalDeviceMemoryProperties(phys, &p);
	for (uint32_t i = 0; i < p.memoryTypeCount; i++)
		if ((bits & 1u << i) && (p.memoryTypes[i].propertyFlags & want) == want)
			return i;
	die("no suitable Vulkan memory type");
	return 0;
}

#define VKCHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { fprintf(stderr, "%s: %s = %d\n", g_prog, #x, r_); exit(1); } } while (0)

//! As long as it takes: with the memory full the GPU has been seen to take 2 s, and a second's limit ended the program, all the
//! windows with it (2026-12-24, by reading). In steps: the driver returns at once for a wait without an end.
static VkResult fence_wait(VkDevice d, VkFence f)
{
	VkResult r;
	while ((r = vkWaitForFences(d, 1, &f, VK_TRUE, 1000000000ull)) == VK_TIMEOUT)
		fprintf(stderr, "%s: the GPU has not finished an upload after a second\n", g_prog);
	return r;
}

static void gfx_init(Gfx &g, VkDeviceSize staging_bytes)
{
	char buf[4096];
	VRCompositor()->GetVulkanInstanceExtensionsRequired(buf, sizeof(buf));
	std::vector<std::string> iext = split(buf);
	std::vector<const char *> ip;
	for (auto &e : iext)
		ip.push_back(e.c_str());
	VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
	app.pApplicationName = g_prog;
	app.apiVersion = VK_API_VERSION_1_1;
	VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	ici.pApplicationInfo = &app;
	ici.enabledExtensionCount = ip.size();
	ici.ppEnabledExtensionNames = ip.data();
	vk_load_global();
	VKCHECK(vkCreateInstance(&ici, nullptr, &g.instance));
	vk_load_instance(g.instance);

	uint64_t out = 0;
	VRSystem()->GetOutputDevice(&out, TextureType_Vulkan, g.instance);
	g.phys = (VkPhysicalDevice)out;
	if (!g.phys) {
		uint32_t n = 1;
		VKCHECK(vkEnumeratePhysicalDevices(g.instance, &n, &g.phys));
	}

	uint32_t nq = 0;
	vkGetPhysicalDeviceQueueFamilyProperties(g.phys, &nq, nullptr);
	std::vector<VkQueueFamilyProperties> qf(nq);
	vkGetPhysicalDeviceQueueFamilyProperties(g.phys, &nq, qf.data());
	for (g.family = 0; g.family < nq; g.family++)
		if (qf[g.family].queueFlags & VK_QUEUE_GRAPHICS_BIT)
			break;
	if (g.family == nq)
		die("no graphics queue");

	VRCompositor()->GetVulkanDeviceExtensionsRequired(g.phys, buf, sizeof(buf));
	std::vector<std::string> dext = split(buf);
	// other processes' buffers (q1apps' direct frames, q1frames.h): external memory by fd, when the driver has it
	uint32_t ne = 0;
	vkEnumerateDeviceExtensionProperties(g.phys, nullptr, &ne, nullptr);
	std::vector<VkExtensionProperties> have(ne);
	vkEnumerateDeviceExtensionProperties(g.phys, nullptr, &ne, have.data());
	auto supported = [&](const char *n) {
		for (auto &e : have)
			if (!strcmp(e.extensionName, n))
				return true;
		return false;
	};
	g.external_fd = supported(VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME) && supported(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
	for (const char *n : {VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME})
		if (g.external_fd && std::find(dext.begin(), dext.end(), n) == dext.end())
			dext.push_back(n);
	std::vector<const char *> dp;
	for (auto &e : dext)
		dp.push_back(e.c_str());
	float prio = 0.5f;
	VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
	qci.queueFamilyIndex = g.family;
	qci.queueCount = 1;
	qci.pQueuePriorities = &prio;
	VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	dci.queueCreateInfoCount = 1;
	dci.pQueueCreateInfos = &qci;
	dci.enabledExtensionCount = dp.size();
	dci.ppEnabledExtensionNames = dp.data();
	VKCHECK(vkCreateDevice(g.phys, &dci, nullptr, &g.device));
	vk_load_device(g.device);
	vkGetDeviceQueue(g.device, g.family, 0, &g.queue);
	DBG("Vulkan: %zu instance, %zu device extensions\n", ip.size(), dp.size());

	VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	bi.size = staging_bytes;
	bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	VKCHECK(vkCreateBuffer(g.device, &bi, nullptr, &g.staging));
	VkMemoryRequirements mr;
	vkGetBufferMemoryRequirements(g.device, g.staging, &mr);
	VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = mem_type(g.phys, mr.memoryTypeBits,
				       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	VKCHECK(vkAllocateMemory(g.device, &mai, nullptr, &g.staging_mem));
	VKCHECK(vkBindBufferMemory(g.device, g.staging, g.staging_mem, 0));
	VKCHECK(vkMapMemory(g.device, g.staging_mem, 0, VK_WHOLE_SIZE, 0, (void **)&g.staging_map));

	VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	pci.queueFamilyIndex = g.family;
	VKCHECK(vkCreateCommandPool(g.device, &pci, nullptr, &g.pool));
	VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	cai.commandPool = g.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VKCHECK(vkAllocateCommandBuffers(g.device, &cai, &g.cmd));
	VKCHECK(vkAllocateCommandBuffers(g.device, &cai, &g.dcmd));
	VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
	VKCHECK(vkCreateFence(g.device, &fci, nullptr, &g.fence));
	VKCHECK(vkCreateFence(g.device, &fci, nullptr, &g.dfence));
}

// in the pixels' own byte order: no swizzle on the CPU
static void surface_init(Gfx &g, Surface &s, uint32_t w, uint32_t h, bool bgr, VkImageUsageFlags more = 0)
{
	s.width = w;
	s.height = h;
	s.first = true;
	s.format = bgr ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8G8B8A8_UNORM;
	VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	// Mutable format: the blob does not compress (UBWC) such an image. vrclient copies the image into its own
	// texture at every SetOverlayTexture (vkCmdCopyImage), and a copy out of a compressed image made the blob
	// allocate, zero and cache-flush a staging buffer the size of the image each time (quest1_vkshim.c, "Readbacks
	// of compressed images"): 2026-12-05, q1apps showing a 1280x720 video, ~30 % of its CPU in kgsl's allocation.
	ii.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
	ii.imageType = VK_IMAGE_TYPE_2D;
	ii.format = s.format;
	ii.extent = {w, h, 1};
	ii.mipLevels = 1;
	ii.arrayLayers = 1;
	ii.samples = VK_SAMPLE_COUNT_1_BIT;
	ii.tiling = VK_IMAGE_TILING_OPTIMAL;
	ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | more;
	ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	VKCHECK(vkCreateImage(g.device, &ii, nullptr, &s.image));
	VkMemoryRequirements mr;
	vkGetImageMemoryRequirements(g.device, s.image, &mr);
	VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = mem_type(g.phys, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	VKCHECK(vkAllocateMemory(g.device, &mai, nullptr, &s.mem));
	VKCHECK(vkBindImageMemory(g.device, s.image, s.mem, 0));
}

static inline void surface_destroy(Gfx &g, Surface &s)
{
	if (s.image)
		vkDestroyImage(g.device, s.image, nullptr);
	if (s.mem)
		vkFreeMemory(g.device, s.mem, nullptr);
	s = Surface();
}

static Texture_t surface_texture(const Gfx &g, const Surface &s, VRVulkanTextureData_t &vk)
{
	vk = {};
	vk.m_nImage = (uint64_t)s.image;
	vk.m_pDevice = g.device;
	vk.m_pPhysicalDevice = g.phys;
	vk.m_pInstance = g.instance;
	vk.m_pQueue = g.queue;
	vk.m_nQueueFamilyIndex = g.family;
	vk.m_nWidth = s.width;
	vk.m_nHeight = s.height;
	vk.m_nFormat = s.format;
	vk.m_nSampleCount = 1;
	return {&vk, TextureType_Vulkan, ColorSpace_Auto};
}

// Copy the rows of [y0, y1) of a width x height 32-bit picture (stride bytes per row) that really changed (an X11
// window damages its whole self every frame, a moving cursor changes a few rows) into the staging buffer
// (opaque, unless it is a see-through one), then into the image, left in TRANSFER_SRC_OPTIMAL as OpenVR expects of submitted Vulkan textures.
// False if nothing changed.
static bool upload(Gfx &g, Surface &s, const uint8_t *pixels, uint32_t stride, uint32_t y0, uint32_t y1)
{
	const size_t row = (size_t)s.width * 4;
	double t0 = now_s();
	if (s.first) {
		y0 = 0;
		y1 = s.height;
		s.shadow.assign(row * s.height, 0);
	}
	uint32_t c0 = y1, c1 = y0;
	for (uint32_t y = y0; y < y1; y++) {
		const uint8_t *src = pixels + (size_t)y * stride;
		uint8_t *p = s.shadow.data() + (size_t)y * row;
		if (!s.first && !memcmp(src, p, row))
			continue;
		memcpy(p, src, row);
		c0 = std::min(c0, y);
		c1 = y + 1;
	}
	if (c1 <= c0) {
		g_cpu_s += now_s() - t0;
		return false;
	}
	// every row of the copied band from this surface's own shadow: the staging buffer is shared by the surfaces
	// (q1apps), the unchanged rows in it may hold another one's
	for (uint32_t y = c0; y < c1; y++) {
		const uint32_t *p = (const uint32_t *)(s.shadow.data() + (size_t)y * row);
		uint32_t *d = (uint32_t *)(g.staging_map + (size_t)y * row);
		for (uint32_t i = 0; i < s.width; i++)
			d[i] = p[i] | (s.see_through ? 0 : 0xff000000u);
	}
	g_cpu_s += now_s() - t0;
	g_changed_rows += c1 - c0;
	y0 = c0;
	y1 = c1;

	VkCommandBufferBeginInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	VKCHECK(vkBeginCommandBuffer(g.cmd, &cbi));
	VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
	b.srcAccessMask = s.first ? 0 : VK_ACCESS_TRANSFER_READ_BIT;
	b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	b.oldLayout = s.first ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.image = s.image;
	b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
	vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
			     nullptr, 1, &b);
	VkBufferImageCopy r{};
	r.bufferOffset = (VkDeviceSize)y0 * s.width * 4;
	r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	r.imageOffset = {0, (int32_t)y0, 0};
	r.imageExtent = {s.width, y1 - y0, 1};
	vkCmdCopyBufferToImage(g.cmd, g.staging, s.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
	b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
	b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	vkCmdPipelineBarrier(g.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
			     VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
			     nullptr, 1, &b);
	VKCHECK(vkEndCommandBuffer(g.cmd));
	VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
	si.commandBufferCount = 1;
	si.pCommandBuffers = &g.cmd;
	VKCHECK(vkQueueSubmit(g.queue, 1, &si, g.fence));
	VKCHECK(fence_wait(g.device, g.fence));
	VKCHECK(vkResetFences(g.device, 1, &g.fence));
	s.first = false;
	return true;
}

//! An image of another process (OPAQUE_FD, taken over), made as it made it; false if the driver refuses it.
static inline bool import_image(Gfx &g, int fd, VkDeviceSize size, uint32_t memory_type, uint32_t w, uint32_t h,
			 VkFormat format, VkImageUsageFlags usage, VkImageCreateFlags flags, VkImage &img,
			 VkDeviceMemory &mem)
{
	VkExternalMemoryImageCreateInfo xii{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
	xii.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
	VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	ii.pNext = &xii;
	ii.flags = flags;
	ii.imageType = VK_IMAGE_TYPE_2D;
	ii.format = format;
	ii.extent = {w, h, 1};
	ii.mipLevels = 1;
	ii.arrayLayers = 1;
	ii.samples = VK_SAMPLE_COUNT_1_BIT;
	ii.tiling = VK_IMAGE_TILING_OPTIMAL;
	ii.usage = usage;
	ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	if (!g.external_fd || vkCreateImage(g.device, &ii, nullptr, &img) != VK_SUCCESS) {
		close(fd);
		return false;
	}
	VkMemoryDedicatedAllocateInfo dai{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
	dai.image = img; // as the exporter's: the blob binds external objects to dedicated allocations only
	VkImportMemoryFdInfoKHR imp{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR};
	imp.pNext = &dai;
	imp.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
	imp.fd = fd; // the driver owns it once the import succeeds
	VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
	mai.pNext = &imp;
	mai.allocationSize = size;
	mai.memoryTypeIndex = memory_type;
	if (vkAllocateMemory(g.device, &mai, nullptr, &mem) != VK_SUCCESS) {
		close(fd);
		vkDestroyImage(g.device, img, nullptr);
		return false;
	}
	if (vkBindImageMemory(g.device, img, mem, 0) != VK_SUCCESS) {
		vkFreeMemory(g.device, mem, nullptr);
		vkDestroyImage(g.device, img, nullptr);
		mem = VK_NULL_HANDLE; // (the caller frees what it finds)
		img = VK_NULL_HANDLE;
		return false;
	}
	return true;
}

//! Wait for the last upload_direct; true if one was pending (its source buffers are free again).
static bool direct_wait(Gfx &g)
{
	if (!g.dbusy)
		return false;
	VKCHECK(fence_wait(g.device, g.dfence));
	VKCHECK(vkResetFences(g.device, 1, &g.dfence));
	g.dbusy = false;
	return true;
}

//! A fence after what is queued now (SteamVR's copy of an image given to SetOverlayTexture): direct_wait waits for it.
static void direct_fence(Gfx &g)
{
	direct_wait(g);
	VKCHECK(vkQueueSubmit(g.queue, 0, nullptr, g.dfence));
	g.dbusy = true;
}

//! A w x h image (TRANSFER_SRC_OPTIMAL) to place at (x, y) of a surface, clipped to it and to [cx0, cx1) x [cy0, cy1).
struct DirectCopy {
	VkImage img;
	uint32_t w, h;
	int x, y;
	int cx0 = 0, cy0 = 0, cx1 = 1 << 30, cy1 = 1 << 30;
};

// The copies, in order (bottom to top), on the GPU only: submitted, not waited for (direct_wait says when the
// buffers are read). The image is left in TRANSFER_SRC_OPTIMAL as upload() leaves it; on a surface never uploaded the
// rest of it is cleared to black first.
static inline bool upload_direct(Gfx &g, Surface &s, const std::vector<DirectCopy> &v)
{
	std::vector<VkImageCopy> regs;
	std::vector<std::pair<VkImage, size_t>> runs;
	for (const DirectCopy &c : v) {
		int x0 = std::max({0, c.x, c.cx0}), y0 = std::max({0, c.y, c.cy0});
		int x1 = std::min({(int)s.width, c.x + (int)c.w, c.cx1}), y1 = std::min({(int)s.height, c.y + (int)c.h, c.cy1});
		if (x1 <= x0 || y1 <= y0)
			continue;
		VkImageCopy r{};
		r.srcSubresource = r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		r.srcOffset = {x0 - c.x, y0 - c.y, 0};
		r.dstOffset = {x0, y0, 0};
		r.extent = {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0), 1};
		regs.push_back(r);
		runs.push_back({c.img, regs.size() - 1});
	}
	if (regs.empty())
		return false;
	direct_wait(g);
	VkCommandBufferBeginInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	VKCHECK(vkBeginCommandBuffer(g.dcmd, &cbi));
	VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
	b.srcAccessMask = s.first ? 0 : VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
	b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	b.oldLayout = s.first ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.image = s.image;
	b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
	vkCmdPipelineBarrier(g.dcmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
			     nullptr, 1, &b);
	if (s.first) {
		VkClearColorValue black{};
		black.float32[3] = 1.0f;
		vkCmdClearColorImage(g.dcmd, s.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &b.subresourceRange);
		VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
		mb.srcAccessMask = mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		vkCmdPipelineBarrier(g.dcmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0,
				     nullptr, 0, nullptr);
		s.shadow.assign((size_t)s.width * 4 * s.height, 0); // what upload() compares against: black
	}
	for (size_t i = 0; i < runs.size(); i++) { // in order, a barrier between: later windows land over earlier ones
		if (i) {
			VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
			mb.srcAccessMask = mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			vkCmdPipelineBarrier(g.dcmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb,
					     0, nullptr, 0, nullptr);
		}
		vkCmdCopyImage(g.dcmd, runs[i].first, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.image,
			       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &regs[runs[i].second]);
	}
	b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
	b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	vkCmdPipelineBarrier(g.dcmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
			     VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
			     nullptr, 1, &b);
	VKCHECK(vkEndCommandBuffer(g.dcmd));
	VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
	si.commandBufferCount = 1;
	si.pCommandBuffers = &g.dcmd;
	VKCHECK(vkQueueSubmit(g.queue, 1, &si, g.dfence));
	g.dbusy = true;
	s.first = false;
	return true;
}
