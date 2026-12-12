// test_semimport: a wait on an emulated timeline semaphore while another thread imports a counter into it.
// Written 2026-12-12 for the layer's ImportSemaphoreFdKHR (quest1_compat_timeline.c), which unmapped the semaphore's
// old counter at once while a wait (WaitSemaphores, a submission's thread) still read it through its own pointer.
//
//   test_semimport [n]   n imports (default 200), each while a wait on the semaphore is in flight on another thread
//
// The waiter waits on B for a value nobody signals, 2 ms at a time; the main thread exports A's counter and imports it
// into B, n times. Prints "OK n imports, w waits" or dies (SIGSEGV: a wait read an unmapped counter).
// Build on the headset: gcc -std=gnu11 -O1 -Wall -I <Vulkan-Headers>/include -o test_semimport test_semimport.c -ldl -lpthread
// Run as steamos through the layer: QUEST1_STEAMVR_COMPAT=1 LD_LIBRARY_PATH=/usr/local/lib/quest1-vk:/opt/hybris/lib
// LD_PRELOAD=/opt/hybris/lib/libbionictls.so ./test_semimport 200
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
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

static VkDevice dev;
static PFN_vkWaitSemaphoresKHR wait_sems;
static VkSemaphore B;
static atomic_bool done;
static atomic_long waits;

static VkSemaphore timeline(PFN_vkCreateSemaphore create)
{
	VkSemaphoreTypeCreateInfo t = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO, NULL, VK_SEMAPHORE_TYPE_TIMELINE, 0};
	VkExportSemaphoreCreateInfo e = {VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO, &t,
	                                 VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT};
	VkSemaphoreCreateInfo ci = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &e};
	VkSemaphore s;
	CHECK(create(dev, &ci, NULL, &s));
	return s;
}

static void *waiter(void *arg)
{
	(void)arg;
	uint64_t v = 1u << 30; // never signalled
	VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO, NULL, 0, 1, &B, &v};
	while (!atomic_load(&done)) {
		VkResult r = wait_sems(dev, &wi, 2000000ull);
		if (r != VK_TIMEOUT && r != VK_SUCCESS) {
			printf("FAIL wait = %d\n", r);
			exit(1);
		}
		atomic_fetch_add(&waits, 1);
	}
	return NULL;
}

int main(int argc, char **argv)
{
	int n = argc > 1 ? atoi(argv[1]) : 200;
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
	PFN_vkCreateDevice create_device = (PFN_vkCreateDevice)gipa(inst, "vkCreateDevice");
	PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)gipa(inst, "vkGetDeviceProcAddr");
	uint32_t one = 1;
	VkPhysicalDevice pd;
	enum_pd(inst, &one, &pd);
	const char *exts[] = {"VK_KHR_external_semaphore_fd", "VK_KHR_timeline_semaphore"};
	VkPhysicalDeviceTimelineSemaphoreFeatures tf = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
	tf.timelineSemaphore = VK_TRUE;
	float prio = 1;
	VkDeviceQueueCreateInfo q = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &prio};
	VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &tf, 0, 1, &q, 0, NULL, 2, exts};
	CHECK(create_device(pd, &dci, NULL, &dev));
	PFN_vkCreateSemaphore create = (PFN_vkCreateSemaphore)gdpa(dev, "vkCreateSemaphore");
	PFN_vkGetSemaphoreFdKHR get_fd = (PFN_vkGetSemaphoreFdKHR)gdpa(dev, "vkGetSemaphoreFdKHR");
	PFN_vkImportSemaphoreFdKHR import_fd = (PFN_vkImportSemaphoreFdKHR)gdpa(dev, "vkImportSemaphoreFdKHR");
	wait_sems = (PFN_vkWaitSemaphoresKHR)gdpa(dev, "vkWaitSemaphoresKHR");
	if (!wait_sems)
		wait_sems = (PFN_vkWaitSemaphoresKHR)gdpa(dev, "vkWaitSemaphores");
	if (!create || !get_fd || !import_fd || !wait_sems) {
		printf("FAIL: missing entry points (run through the layer)\n");
		return 1;
	}
	B = timeline(create);
	pthread_t th;
	pthread_create(&th, NULL, waiter, NULL);
	for (int i = 0; i < n; i++) {
		VkSemaphore A = timeline(create);
		VkSemaphoreGetFdInfoKHR gi = {VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, NULL, A,
		                              VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT};
		int fd = -1;
		CHECK(get_fd(dev, &gi, &fd));
		usleep(1000); // a wait is in flight on B's current counter
		VkImportSemaphoreFdInfoKHR ii = {VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR, NULL, B, 0,
		                                 VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT, fd};
		CHECK(import_fd(dev, &ii));
		usleep(3000); // the wait wakes up and reads its counter again
		((PFN_vkDestroySemaphore)gdpa(dev, "vkDestroySemaphore"))(dev, A, NULL);
	}
	atomic_store(&done, 1);
	pthread_join(th, NULL);
	printf("OK %d imports, %ld waits\n", n, atomic_load(&waits));
	return 0;
}
