// test_importlife: does an import keep an exported memory's pages after the exporter frees it?
// Written 2026-12-12 for vrcompositor's heap corruptions around shared overlay images (docs/todo.md): vrcompositor
// exports an overlay image's memory, a client imports it and keeps drawing into it, and vrcompositor frees its own
// allocation when the overlay goes. If the driver gave the pages back then, the client's writes would land in memory
// the system has given to someone else.
//
//   test_importlife   one round: export (host-visible, 4 MB), fill with 0xAA, import the fd, free the export, then
//                     allocate and fill 64 MB of each (driver memory with 0x55, malloc'd memory with 0x33) and read the import
//
// Prints "OK: the import kept its pages" or "PAGES REUSED: ..." (with how many bytes changed and to what).
// Build on the headset: gcc -std=gnu11 -O1 -Wall -o test_importlife test_importlife.c -ldl
// Run as steamos, straight on the driver (QUEST1_VKSHIM_LAYER=none) or through the layer (QUEST1_STEAMVR_COMPAT=1), with
// LD_LIBRARY_PATH=/usr/local/lib/quest1-vk:/opt/hybris/lib LD_PRELOAD=/opt/hybris/lib/libbionictls.so
#define _GNU_SOURCE
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(x)                                                                                                       \
	do {                                                                                                           \
		VkResult r_ = (x);                                                                                     \
		if (r_ != VK_SUCCESS) {                                                                                \
			printf("FAIL line %d: %s = %d\n", __LINE__, #x, r_);                                           \
			exit(1);                                                                                       \
		}                                                                                                      \
	} while (0)

#define SIZE (4u << 20)

int main(void)
{
	void *lib = dlopen("libvulkan.so.1", RTLD_NOW);
	if (!lib) {
		printf("FAIL dlopen: %s\n", dlerror());
		return 1;
	}
	PFN_vkGetInstanceProcAddr gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
	PFN_vkCreateInstance create_instance = (PFN_vkCreateInstance)gipa(VK_NULL_HANDLE, "vkCreateInstance");
	VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
	app.apiVersion = VK_API_VERSION_1_1;
	VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app};
	VkInstance inst;
	CHECK(create_instance(&ici, NULL, &inst));
	PFN_vkEnumeratePhysicalDevices enum_pd = (PFN_vkEnumeratePhysicalDevices)gipa(inst, "vkEnumeratePhysicalDevices");
	PFN_vkGetPhysicalDeviceMemoryProperties memprops =
	    (PFN_vkGetPhysicalDeviceMemoryProperties)gipa(inst, "vkGetPhysicalDeviceMemoryProperties");
	PFN_vkCreateDevice create_device = (PFN_vkCreateDevice)gipa(inst, "vkCreateDevice");
	PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)gipa(inst, "vkGetDeviceProcAddr");
	uint32_t one = 1;
	VkPhysicalDevice pd;
	enum_pd(inst, &one, &pd);
	VkPhysicalDeviceMemoryProperties mp;
	memprops(pd, &mp);
	const char *exts[] = {"VK_KHR_external_memory_fd", "VK_KHR_dedicated_allocation", "VK_KHR_get_memory_requirements2"};
	float prio = 1;
	VkDeviceQueueCreateInfo q = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &prio};
	VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0, 1, &q, 0, NULL, 3, exts};
	VkDevice dev;
	CHECK(create_device(pd, &dci, NULL, &dev));
	PFN_vkAllocateMemory AllocateMemory = (PFN_vkAllocateMemory)gdpa(dev, "vkAllocateMemory");
	PFN_vkFreeMemory FreeMemory = (PFN_vkFreeMemory)gdpa(dev, "vkFreeMemory");
	PFN_vkMapMemory MapMemory = (PFN_vkMapMemory)gdpa(dev, "vkMapMemory");
	PFN_vkGetMemoryFdKHR GetMemoryFd = (PFN_vkGetMemoryFdKHR)gdpa(dev, "vkGetMemoryFdKHR");
	uint32_t type; // host-visible, among the image's (below)
	// (the driver exports and imports only an image's dedicated allocation: a linear one, so that it can be mapped)
	PFN_vkCreateImage CreateImage = (PFN_vkCreateImage)gdpa(dev, "vkCreateImage");
	PFN_vkBindImageMemory BindImageMemory = (PFN_vkBindImageMemory)gdpa(dev, "vkBindImageMemory");
	PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements =
	    (PFN_vkGetImageMemoryRequirements)gdpa(dev, "vkGetImageMemoryRequirements");
	VkExternalMemoryImageCreateInfo ei = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, NULL,
	                                      VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
	VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ei};
	ci.imageType = VK_IMAGE_TYPE_2D;
	ci.format = VK_FORMAT_R8G8B8A8_UNORM;
	ci.extent = (VkExtent3D){1024, 1024, 1};
	ci.mipLevels = ci.arrayLayers = 1;
	ci.samples = VK_SAMPLE_COUNT_1_BIT;
	ci.tiling = VK_IMAGE_TILING_LINEAR;
	ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	VkImage buf, buf2;
	CHECK(CreateImage(dev, &ci, NULL, &buf));
	CHECK(CreateImage(dev, &ci, NULL, &buf2));
	VkMemoryRequirements req;
	GetImageMemoryRequirements(dev, buf, &req);
	for (type = 0; type < mp.memoryTypeCount; type++)
		if ((req.memoryTypeBits & (1u << type)) &&
		    (mp.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
			break;
	if (req.size < SIZE || type == mp.memoryTypeCount) {
		printf("FAIL: image memory %llu bytes, types 0x%x \n", (unsigned long long)req.size,
		       req.memoryTypeBits);
		return 1;
	}
	VkMemoryDedicatedAllocateInfo ded = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, NULL, buf};
	VkExportMemoryAllocateInfo ex = {VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &ded,
	                                 VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
	VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &ex, req.size, type};
	VkDeviceMemory mem, mem2;
	CHECK(AllocateMemory(dev, &ai, NULL, &mem));
	CHECK(BindImageMemory(dev, buf, mem, 0));
	unsigned char *p;
	CHECK(MapMemory(dev, mem, 0, SIZE, 0, (void **)&p));
	memset(p, 0xAA, SIZE);
	VkMemoryGetFdInfoKHR gi = {VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, NULL, mem,
	                           VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
	int fd;
	CHECK(GetMemoryFd(dev, &gi, &fd));
	VkMemoryDedicatedAllocateInfo ded2 = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, NULL, buf2};
	VkImportMemoryFdInfoKHR ii = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, &ded2,
	                              VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, fd};
	VkMemoryAllocateInfo ai2 = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &ii, req.size, type};
	CHECK(AllocateMemory(dev, &ai2, NULL, &mem2));
	CHECK(BindImageMemory(dev, buf2, mem2, 0));
	unsigned char *p2;
	CHECK(MapMemory(dev, mem2, 0, SIZE, 0, (void **)&p2));
	// (non-coherent memory: the driver's own mapping, written through the CPU's cache; read back the same way)
	size_t same = 0;
	for (size_t i = 0; i < SIZE; i++)
		same += p2[i] == 0xAA;
	printf("import sees the export's bytes: %zu of %u\n", same, SIZE);
	FreeMemory(dev, mem, NULL); // (unmaps p)
	printf("export freed; the import still reads 0xAA: %s\n", p2[0] == 0xAA && p2[SIZE - 1] == 0xAA ? "yes" : "no");
	// pressure: driver memory and CPU memory, both filled, to take any pages that went back to the system
	enum { N = 16 }; // 64 MB of each: enough for the pages a 4 MB free gives back, little for a 4 GB headset
	VkDeviceMemory big[N];
	for (int i = 0; i < N; i++) {
		VkMemoryAllocateInfo bi = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, SIZE, type};
		CHECK(AllocateMemory(dev, &bi, NULL, &big[i]));
		unsigned char *bp;
		CHECK(MapMemory(dev, big[i], 0, SIZE, 0, (void **)&bp));
		memset(bp, 0x55, SIZE);
	}
	for (int i = 0; i < N; i++) {
		unsigned char *m = malloc(SIZE);
		memset(m, 0x33, SIZE);
	}
	size_t aa = 0, x55 = 0, x33 = 0;
	for (size_t i = 0; i < SIZE; i++) {
		aa += p2[i] == 0xAA;
		x55 += p2[i] == 0x55;
		x33 += p2[i] == 0x33;
	}
	if (aa == SIZE)
		printf("OK: the import kept its pages (all %u bytes still 0xAA)\n", SIZE);
	else
		printf("PAGES REUSED: %zu of %u bytes changed (0x55 driver: %zu, 0x33 malloc: %zu)\n", SIZE - aa, SIZE, x55,
		       x33);
	return 0;
}
