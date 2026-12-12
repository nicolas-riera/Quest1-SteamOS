// test_exportfd: who owns the fd that vkGetMemoryFdKHR gives for an exportable image's memory (OPAQUE_FD).
// Written 2026-12-12 for vrcompositor's crash when overlays go and come (docs/desktop.md, "The crash that parking
// avoids"): vrcompositor imported a stale fd number, the driver's own fd of a freed exported memory. The Vulkan spec
// gives the caller that fd, to close when it wants; a driver that also closes it at vkFreeMemory leaves the caller a
// number that the next open() or memfd_create() takes.
//
//   test_exportfd [n]   n rounds (default 3): an image like an overlay's (1280x720 RGBA, dedicated exportable memory),
//                       two fds from vkGetMemoryFdKHR, the memory freed, then each fd checked: still open on the same
//                       file, or closed (or another file) behind the caller's back
//
// Prints one line per fd and a summary, "OK: the fds stay the caller's" or "DRIVER CLOSES: ...".
// Build on the headset: gcc -std=gnu11 -O1 -Wall -o test_exportfd test_exportfd.c -ldl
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
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(x)                                                                                                       \
	do {                                                                                                           \
		VkResult r_ = (x);                                                                                     \
		if (r_ != VK_SUCCESS) {                                                                                \
			printf("FAIL line %d: %s = %d\n", __LINE__, #x, r_);                                           \
			exit(1);                                                                                       \
		}                                                                                                      \
	} while (0)

static const char *what(int fd, char *buf, size_t n)
{
	char p[64];
	snprintf(p, sizeof(p), "/proc/self/fd/%d", fd);
	ssize_t k = readlink(p, buf, n - 1);
	buf[k > 0 ? k : 0] = 0;
	return k > 0 ? buf : "(closed)";
}

int main(int argc, char **argv)
{
	int n = argc > 1 ? atoi(argv[1]) : 3;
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
#define DF(T, name) T name = (T)gdpa(dev, "vk" #name)
	DF(PFN_vkCreateImage, CreateImage);
	DF(PFN_vkDestroyImage, DestroyImage);
	DF(PFN_vkGetImageMemoryRequirements, GetImageMemoryRequirements);
	DF(PFN_vkAllocateMemory, AllocateMemory);
	DF(PFN_vkFreeMemory, FreeMemory);
	DF(PFN_vkBindImageMemory, BindImageMemory);
	PFN_vkGetMemoryFdKHR GetMemoryFd = (PFN_vkGetMemoryFdKHR)gdpa(dev, "vkGetMemoryFdKHR");
	if (!GetMemoryFd) {
		printf("FAIL: no vkGetMemoryFdKHR\n");
		return 1;
	}
	int closed = 0, kept = 0;
	for (int round = 0; round < n; round++) {
		VkExternalMemoryImageCreateInfo ext = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, NULL,
		                                      VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
		VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ext};
		ci.imageType = VK_IMAGE_TYPE_2D;
		ci.format = VK_FORMAT_R8G8B8A8_UNORM;
		ci.extent = (VkExtent3D){1280, 720, 1};
		ci.mipLevels = ci.arrayLayers = 1;
		ci.samples = VK_SAMPLE_COUNT_1_BIT;
		ci.tiling = VK_IMAGE_TILING_OPTIMAL;
		ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
		VkImage img;
		CHECK(CreateImage(dev, &ci, NULL, &img));
		VkMemoryRequirements req;
		GetImageMemoryRequirements(dev, img, &req);
		uint32_t type = 0;
		while (type < mp.memoryTypeCount &&
		       (!(req.memoryTypeBits & (1u << type)) ||
		        !(mp.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)))
			type++;
		VkMemoryDedicatedAllocateInfo ded = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, NULL, img};
		VkExportMemoryAllocateInfo ex = {VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &ded,
		                                 VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
		VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &ex, req.size, type};
		VkDeviceMemory mem;
		CHECK(AllocateMemory(dev, &ai, NULL, &mem));
		CHECK(BindImageMemory(dev, img, mem, 0));
		VkMemoryGetFdInfoKHR gi = {VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, NULL, mem,
		                           VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
		int fd[2];
		struct stat st[2];
		char b[256];
		for (int k = 0; k < 2; k++) {
			CHECK(GetMemoryFd(dev, &gi, &fd[k]));
			fstat(fd[k], &st[k]);
			printf("round %d: fd %d = %s (memory %llu bytes)\n", round, fd[k], what(fd[k], b, sizeof(b)),
			       (unsigned long long)req.size);
		}
		// the same memory imported again from one of its fds (as vrcompositor imports a client's image), then its fd
		// asked of the imported memory (as vrcompositor does to share it on)
		int imp = fcntl(fd[0], F_DUPFD_CLOEXEC, 0);
		VkImage img2;
		CHECK(CreateImage(dev, &ci, NULL, &img2));
		VkMemoryDedicatedAllocateInfo ded2 = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, NULL, img2};
		VkImportMemoryFdInfoKHR ii = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, &ded2,
		                              VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, imp};
		VkMemoryAllocateInfo ai2 = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &ii, req.size, type};
		VkDeviceMemory mem2;
		CHECK(AllocateMemory(dev, &ai2, NULL, &mem2));
		CHECK(BindImageMemory(dev, img2, mem2, 0));
		printf("  imported fd %d (now the driver's): %s\n", imp, what(imp, b, sizeof(b)));
		VkMemoryGetFdInfoKHR gi2 = {VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, NULL, mem2,
		                            VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
		int fd2 = -1;
		VkResult r2 = GetMemoryFd(dev, &gi2, &fd2);
		struct stat st2 = {0};
		if (r2 == VK_SUCCESS)
			fstat(fd2, &st2);
		printf("  fd of the imported memory: %d (result %d)%s\n", fd2, r2,
		       fd2 == imp ? ": THE DRIVER'S OWN (the one it was given)" : "");
		DestroyImage(dev, img2, NULL);
		FreeMemory(dev, mem2, NULL);
		if (r2 == VK_SUCCESS) {
			struct stat now;
			if (fcntl(fd2, F_GETFD) < 0 || fstat(fd2, &now) != 0 || now.st_ino != st2.st_ino) {
				printf("  after vkFreeMemory of the import: fd %d closed or another file\n", fd2);
				closed++;
			} else {
				printf("  after vkFreeMemory of the import: fd %d still open on the same file\n", fd2);
				kept++;
				close(fd2);
			}
		}
		DestroyImage(dev, img, NULL);
		FreeMemory(dev, mem, NULL);
		for (int k = 0; k < 2; k++) {
			struct stat now;
			if (fcntl(fd[k], F_GETFD) < 0) {
				printf("  after vkFreeMemory: fd %d closed\n", fd[k]);
				closed++;
			} else if (fstat(fd[k], &now) != 0 || now.st_ino != st[k].st_ino || now.st_dev != st[k].st_dev) {
				printf("  after vkFreeMemory: fd %d is another file now: %s\n", fd[k], what(fd[k], b, sizeof(b)));
				closed++;
			} else {
				printf("  after vkFreeMemory: fd %d still open on the same file\n", fd[k]);
				kept++;
				close(fd[k]);
			}
		}
	}
	if (closed)
		printf("DRIVER CLOSES: %d of %d fds closed or reused after vkFreeMemory\n", closed, closed + kept);
	else
		printf("OK: the fds stay the caller's (%d)\n", kept);
	return 0;
}
