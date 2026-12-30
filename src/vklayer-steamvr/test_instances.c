// The shim creates a device with the instance its physical device is of, never a destroyed one (quest1_vkshim.c).
// Beat Saber on Proton, 2026-12-28: it made and destroyed several instances, and vkCreateDevice got a destroyed one.
// Two builds of this file: with -DFAKE_DRIVER the library the shim passes on to (QUEST1_VKSHIM_NEXT), without it the
// program, run with the path of the shim.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#ifdef FAKE_DRIVER

// an instance, its physical device and its devices begin with the same word, as Android's loader makes them
struct handle
{
	void *word;
	int live;
};
static struct handle instances[8], devices[8], device;
static int made;
static VkInstance asked; //!< who was asked for vkCreateDevice

static VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *a, VkInstance *out)
{
	struct handle *h = &instances[made];
	h->word = h;
	h->live = 1;
	devices[made].word = h;
	made++;
	*out = (VkInstance)h;
	return VK_SUCCESS;
}

static void VKAPI_CALL DestroyInstance(VkInstance i, const VkAllocationCallbacks *a) { ((struct handle *)i)->live = 0; }

static VkResult VKAPI_CALL EnumeratePhysicalDevices(VkInstance i, uint32_t *n, VkPhysicalDevice *pd)
{
	*n = 1;
	if (pd)
		*pd = (VkPhysicalDevice)&devices[(struct handle *)i - instances];
	return VK_SUCCESS;
}

static VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice pd, const VkDeviceCreateInfo *ci, const VkAllocationCallbacks *a,
                                        VkDevice *out)
{
	if ((void *)asked != ((struct handle *)pd)->word) {
		printf("vkCreateDevice was looked up in another instance\n");
		exit(1);
	}
	device.word = &device;
	*out = (VkDevice)&device;
	return VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance i, const char *name)
{
	if (i && !((struct handle *)i)->live) {
		printf("%s was looked up in a destroyed instance\n", name);
		exit(1);
	}
#define F(n)                                                                                                           \
	if (!strcmp(name, "vk" #n))                                                                                    \
		return (PFN_vkVoidFunction)n;
	F(CreateInstance)
	F(DestroyInstance)
	F(EnumeratePhysicalDevices)
	if (!strcmp(name, "vkCreateDevice")) {
		asked = i;
		return (PFN_vkVoidFunction)CreateDevice;
	}
	return NULL;
}

#else

#include <dlfcn.h>

static PFN_vkGetInstanceProcAddr gipa;
#define GET(i, n) PFN_vk##n n = (PFN_vk##n)gipa(i, "vk" #n)

static VkInstance instance(VkPhysicalDevice *pd)
{
	GET(VK_NULL_HANDLE, CreateInstance);
	VkInstanceCreateInfo ci = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
	VkInstance i;
	if (CreateInstance(&ci, NULL, &i) != VK_SUCCESS)
		exit(1);
	GET(i, EnumeratePhysicalDevices);
	uint32_t n = 1;
	EnumeratePhysicalDevices(i, &n, pd);
	return i;
}

int main(int argc, char **argv)
{
	void *shim = dlopen(argv[1], RTLD_NOW);
	if (!shim) {
		printf("%s\n", dlerror());
		return 1;
	}
	gipa = (PFN_vkGetInstanceProcAddr)dlsym(shim, "vkGetInstanceProcAddr");
	VkPhysicalDevice a, b;
	VkInstance ia = instance(&a);
	GET(ia, CreateDevice); // taken before the next instance: the shim must not go by the latest lookup
	VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
	VkDevice d;
	VkInstance ib = instance(&b);
	if (CreateDevice(a, &dci, NULL, &d) != VK_SUCCESS) // a second one lives
		return 1;
	GET(ib, DestroyInstance);
	DestroyInstance(ib, NULL);
	if (CreateDevice(a, &dci, NULL, &d) != VK_SUCCESS) // and is gone
		return 1;
	printf("ok\n");
	return 0;
}

#endif
