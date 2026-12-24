// test_exports: a program linked with -lvulkan, on the shim: its functions by their symbols (quest1_exports.c).
//
// Run by tests/test_vkshim_exports.py on Mesa. On the headset, as steamos:
//   LD_LIBRARY_PATH=/usr/local/lib/quest1-vk:/opt/hybris/lib LD_PRELOAD=/opt/hybris/lib/libbionictls.so ./test_exports
// Two instances and three devices, one after the other and at the same time: each call must reach its own. No window.
#include <vulkan/vulkan.h>

#include <stdint.h>
#include <stdio.h>
#include <time.h>

// a window system's function, without its header
VkResult vkCreateXlibSurfaceKHR(VkInstance, const void *, const VkAllocationCallbacks *, VkSurfaceKHR *);

#define CHECK(c)                                                                                                       \
	do {                                                                                                           \
		if (!(c)) {                                                                                            \
			printf("line %d: %s\n", __LINE__, #c);                                                         \
			return 1;                                                                                      \
		}                                                                                                      \
	} while (0)

struct one
{
	VkInstance in;
	VkPhysicalDevice pd;
	VkDevice dev;
	VkQueue q;
	VkCommandPool pool;
	VkCommandBuffer cb;
	VkBuffer buf;
	VkDeviceMemory mem;
	uint32_t *p;
};

static int make_device(struct one *o)
{
	VkQueueFamilyProperties fam[8];
	uint32_t n = 8;
	vkGetPhysicalDeviceQueueFamilyProperties(o->pd, &n, fam); // the one helloxr stopped at
	CHECK(n >= 1 && (fam[0].queueFlags & VK_QUEUE_GRAPHICS_BIT));
	float prio = 1;
	VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio};
	VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi};
	CHECK(vkCreateDevice(o->pd, &di, NULL, &o->dev) == VK_SUCCESS);
	vkGetDeviceQueue(o->dev, 0, 0, &o->q);
	VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 256, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
	CHECK(vkCreateBuffer(o->dev, &bi, NULL, &o->buf) == VK_SUCCESS);
	VkMemoryRequirements r;
	vkGetBufferMemoryRequirements(o->dev, o->buf, &r);
	VkPhysicalDeviceMemoryProperties mp;
	vkGetPhysicalDeviceMemoryProperties(o->pd, &mp);
	const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	uint32_t t = 0;
	while (t < mp.memoryTypeCount && !((r.memoryTypeBits >> t & 1) && (mp.memoryTypes[t].propertyFlags & want) == want))
		t++;
	CHECK(t < mp.memoryTypeCount);
	VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, r.size, t};
	CHECK(vkAllocateMemory(o->dev, &ai, NULL, &o->mem) == VK_SUCCESS);
	CHECK(vkBindBufferMemory(o->dev, o->buf, o->mem, 0) == VK_SUCCESS);
	CHECK(vkMapMemory(o->dev, o->mem, 0, VK_WHOLE_SIZE, 0, (void **)&o->p) == VK_SUCCESS);
	VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
	                              .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
	CHECK(vkCreateCommandPool(o->dev, &pi, NULL, &o->pool) == VK_SUCCESS);
	VkCommandBufferAllocateInfo ci = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, o->pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
	CHECK(vkAllocateCommandBuffers(o->dev, &ci, &o->cb) == VK_SUCCESS);
	return 0;
}
static void drop_device(struct one *o)
{
	vkDestroyCommandPool(o->dev, o->pool, NULL);
	vkDestroyBuffer(o->dev, o->buf, NULL);
	vkFreeMemory(o->dev, o->mem, NULL);
	vkDestroyDevice(o->dev, NULL);
}
static int make_instance(struct one *o)
{
	VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1};
	VkInstanceCreateInfo ii = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
	CHECK(vkCreateInstance(&ii, NULL, &o->in) == VK_SUCCESS);
	uint32_t n = 1;
	CHECK(vkEnumeratePhysicalDevices(o->in, &n, &o->pd) >= 0 && n == 1);
	return 0;
}
static int fill(struct one *o, uint32_t v)
{
	VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	CHECK(vkBeginCommandBuffer(o->cb, &bi) == VK_SUCCESS);
	vkCmdFillBuffer(o->cb, o->buf, 0, 256, v);
	CHECK(vkEndCommandBuffer(o->cb) == VK_SUCCESS);
	VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &o->cb};
	CHECK(vkQueueSubmit(o->q, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS);
	CHECK(vkQueueWaitIdle(o->q) == VK_SUCCESS);
	CHECK(o->p[0] == v && o->p[63] == v);
	return 0;
}

int main(void)
{
	struct one a = {0}, b = {0}, c;
	if (make_instance(&a) || make_device(&a) || make_instance(&b) || make_device(&b))
		return 1;
	c = a; // a second device of the first instance
	if (make_device(&c) || fill(&a, 1) || fill(&b, 2) || fill(&c, 3) || fill(&a, 4))
		return 1;

	VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
	vkGetPhysicalDeviceProperties2(a.pd, &p2); // Vulkan 1.1
	CHECK(p2.properties.deviceName[0]);

	VkSurfaceKHR surface;
	CHECK(vkCreateXlibSurfaceKHR(a.in, NULL, NULL, &surface) == VK_ERROR_EXTENSION_NOT_PRESENT); // not turned on: no crash

	// a call by its symbol against the same by pointer, the best of ten turns: the difference is a comparison and two loads
	PFN_vkCmdSetDepthBounds f = (PFN_vkCmdSetDepthBounds)vkGetDeviceProcAddr(a.dev, "vkCmdSetDepthBounds");
	VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	double best[2] = {1e9, 1e9};
	for (int turn = 0; turn < 20; turn++) {
		struct timespec t0, t1;
		CHECK(vkBeginCommandBuffer(a.cb, &bi) == VK_SUCCESS);
		clock_gettime(CLOCK_MONOTONIC, &t0);
		for (int i = 0; i < 20000; i++)
			(turn & 1 ? vkCmdSetDepthBounds : f)(a.cb, 0, 1);
		clock_gettime(CLOCK_MONOTONIC, &t1);
		CHECK(vkEndCommandBuffer(a.cb) == VK_SUCCESS);
		double ns = ((t1.tv_sec - t0.tv_sec) * 1e9 + (t1.tv_nsec - t0.tv_nsec)) / 20000;
		if (ns < best[turn & 1])
			best[turn & 1] = ns;
	}
	printf("a call by pointer %.1f ns, by symbol %.1f ns\n", best[0], best[1]);

	vkDestroyDevice(VK_NULL_HANDLE, NULL);
	vkDestroyInstance(VK_NULL_HANDLE, NULL);
	drop_device(&c);
	if (fill(&a, 5) || make_device(&c) || fill(&c, 6)) // a new device, perhaps at the old one's address
		return 1;
	drop_device(&c);
	drop_device(&b);
	vkDestroyInstance(b.in, NULL);
	if (fill(&a, 7))
		return 1;
	drop_device(&a);
	vkDestroyInstance(a.in, NULL);
	printf("ok\n");
	return 0;
}
