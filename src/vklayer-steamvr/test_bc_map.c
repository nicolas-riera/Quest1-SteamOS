// A BC texture whose memory the program maps with vkMapMemory2, as Wine does, is rewritten like any other (quest1_vkshim.c).
// Two builds of this file: with -DFAKE_DRIVER the library the shim passes on to (QUEST1_VKSHIM_NEXT), without it the
// program, run with the path of the shim and QUEST1_VKSHIM_BC=1.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define SIZE (1u << 20)

#ifdef FAKE_DRIVER

static void *word = &word; // the first word of every dispatchable handle
static struct { void *word; } instance = {&word}, physical = {&word}, device = {&word}, commands = {&word};
struct mem { char *p; int maps; };
static uint64_t handles = 0x1000;
int fake_source_is_the_programs; //!< of the last copy to an image
static VkBuffer programs;

static VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo *c, const VkAllocationCallbacks *a, VkInstance *o)
{
	*o = (VkInstance)&instance;
	return VK_SUCCESS;
}
static VkResult VKAPI_CALL EnumeratePhysicalDevices(VkInstance i, uint32_t *n, VkPhysicalDevice *pd)
{
	*n = 1;
	if (pd)
		*pd = (VkPhysicalDevice)&physical;
	return VK_SUCCESS;
}
static VkResult VKAPI_CALL EnumerateDeviceExtensionProperties(VkPhysicalDevice p, const char *l, uint32_t *n,
                                                              VkExtensionProperties *e)
{
	*n = 0;
	return VK_SUCCESS;
}
static VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice p, const VkDeviceCreateInfo *c, const VkAllocationCallbacks *a,
                                        VkDevice *o)
{
	*o = (VkDevice)&device;
	return VK_SUCCESS;
}
static void VKAPI_CALL GetPhysicalDeviceMemoryProperties(VkPhysicalDevice p, VkPhysicalDeviceMemoryProperties *m)
{
	memset(m, 0, sizeof(*m));
	m->memoryTypeCount = 1;
	m->memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
}
static VkResult VKAPI_CALL AllocateMemory(VkDevice d, const VkMemoryAllocateInfo *c, const VkAllocationCallbacks *a,
                                          VkDeviceMemory *o)
{
	struct mem *m = calloc(1, sizeof(*m));
	m->p = calloc(1, c->allocationSize);
	*o = (VkDeviceMemory)m;
	return VK_SUCCESS;
}
static void VKAPI_CALL FreeMemory(VkDevice d, VkDeviceMemory m, const VkAllocationCallbacks *a) {}
static VkResult VKAPI_CALL MapMemory(VkDevice d, VkDeviceMemory m, VkDeviceSize off, VkDeviceSize n, VkMemoryMapFlags f, void **p)
{
	if (++((struct mem *)m)->maps != 1) {
		printf("the driver was asked to map mapped memory\n");
		exit(1);
	}
	*p = ((struct mem *)m)->p + off;
	return VK_SUCCESS;
}
static void VKAPI_CALL UnmapMemory(VkDevice d, VkDeviceMemory m) { ((struct mem *)m)->maps--; }
static VkResult VKAPI_CALL CreateBuffer(VkDevice d, const VkBufferCreateInfo *c, const VkAllocationCallbacks *a, VkBuffer *o)
{
	*o = (VkBuffer)(handles += 16);
	if (!programs)
		programs = *o;
	return VK_SUCCESS;
}
static void VKAPI_CALL DestroyBuffer(VkDevice d, VkBuffer b, const VkAllocationCallbacks *a) {}
static void VKAPI_CALL GetBufferMemoryRequirements(VkDevice d, VkBuffer b, VkMemoryRequirements *r)
{
	*r = (VkMemoryRequirements){16 * SIZE, 64, 1};
}
static VkResult VKAPI_CALL BindBufferMemory(VkDevice d, VkBuffer b, VkDeviceMemory m, VkDeviceSize o) { return VK_SUCCESS; }
static VkResult VKAPI_CALL CreateImage(VkDevice d, const VkImageCreateInfo *c, const VkAllocationCallbacks *a, VkImage *o)
{
	*o = (VkImage)(handles += 16);
	return VK_SUCCESS;
}
static VkResult VKAPI_CALL AllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo *a, VkCommandBuffer *o)
{
	*o = (VkCommandBuffer)&commands;
	return VK_SUCCESS;
}
static VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer c, const VkCommandBufferBeginInfo *b) { return VK_SUCCESS; }
static void VKAPI_CALL CmdCopyBufferToImage(VkCommandBuffer cb, VkBuffer b, VkImage i, VkImageLayout l, uint32_t n,
                                            const VkBufferImageCopy *r)
{
	fake_source_is_the_programs = b == programs;
}

#define F(n)                                                                                                           \
	if (!strcmp(name, "vk" #n))                                                                                    \
		return (PFN_vkVoidFunction)n;

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice d, const char *name)
{
	F(AllocateMemory) F(FreeMemory) F(MapMemory) F(UnmapMemory) F(CreateBuffer) F(DestroyBuffer)
	F(GetBufferMemoryRequirements) F(BindBufferMemory) F(CreateImage) F(AllocateCommandBuffers) F(BeginCommandBuffer)
	F(CmdCopyBufferToImage)
	return NULL;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance i, const char *name)
{
	F(CreateInstance) F(EnumeratePhysicalDevices) F(EnumerateDeviceExtensionProperties) F(CreateDevice)
	F(GetPhysicalDeviceMemoryProperties)
	return vkGetDeviceProcAddr(VK_NULL_HANDLE, name);
}

#else

#include <dlfcn.h>

#define GET(n) PFN_vk##n n = (PFN_vk##n)gipa(in, "vk" #n)
#define DEV(n) PFN_vk##n n = (PFN_vk##n)gdpa(d, "vk" #n)

int main(int argc, char **argv)
{
	void *shim = dlopen(argv[1], RTLD_NOW);
	if (!shim) {
		printf("%s\n", dlerror());
		return 1;
	}
	PFN_vkGetInstanceProcAddr gipa = (PFN_vkGetInstanceProcAddr)dlsym(shim, "vkGetInstanceProcAddr");
	PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)dlsym(shim, "vkGetDeviceProcAddr");
	VkInstance in = VK_NULL_HANDLE;
	GET(CreateInstance);
	VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	CreateInstance(&ici, NULL, &in);
	GET(EnumeratePhysicalDevices);
	VkPhysicalDevice pd;
	uint32_t n = 1;
	EnumeratePhysicalDevices(in, &n, &pd);
	GET(CreateDevice);
	VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	VkDevice d;
	if (CreateDevice(pd, &dci, NULL, &d) != VK_SUCCESS)
		return 1;
	int *raw = (int *)dlsym(dlopen(getenv("QUEST1_VKSHIM_NEXT"), RTLD_NOW), "fake_source_is_the_programs");
	DEV(AllocateMemory);
	DEV(MapMemory2KHR);
	DEV(UnmapMemory2KHR);
	DEV(CreateBuffer);
	DEV(BindBufferMemory);
	DEV(CreateImage);
	DEV(AllocateCommandBuffers);
	DEV(BeginCommandBuffer);
	DEV(CmdCopyBufferToImage);
	if (!MapMemory2KHR || !UnmapMemory2KHR) {
		printf("no vkMapMemory2KHR\n");
		return 1;
	}
	VkMemoryAllocateInfo mi = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, SIZE, 0};
	VkDeviceMemory m;
	AllocateMemory(d, &mi, NULL, &m);
	VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = SIZE};
	VkBuffer b;
	CreateBuffer(d, &bi, NULL, &b);
	BindBufferMemory(d, b, m, 0);
	VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandBufferCount = 1};
	VkCommandBuffer cb;
	AllocateCommandBuffers(d, &ai, &cb);
	VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	BeginCommandBuffer(cb, &begin);
	VkImageCreateInfo ii = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
	                        .format = VK_FORMAT_BC7_UNORM_BLOCK, .extent = {64, 64, 1}, .mipLevels = 1, .arrayLayers = 1,
	                        .samples = VK_SAMPLE_COUNT_1_BIT};
	VkImage img;
	CreateImage(d, &ii, NULL, &img);
	VkMemoryMapInfoKHR map = {VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR, .memory = m, .size = VK_WHOLE_SIZE};
	VkMemoryUnmapInfoKHR unmap = {VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO_KHR, .memory = m};
	VkBufferImageCopy r = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {64, 64, 1}};
	void *p;
	for (int again = 0; again < 2; again++) { // unmapped before the copy is recorded, then mapped once more
		if (MapMemory2KHR(d, &map, &p) != VK_SUCCESS)
			return 1;
		memset(p, 0, 64 * 64);
		UnmapMemory2KHR(d, &unmap);
		*raw = 1;
		CmdCopyBufferToImage(cb, b, img, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
		if (*raw) {
			printf("the texture went to the GPU as it was\n");
			return 1;
		}
	}
	printf("ok\n");
	return 0;
}

#endif
