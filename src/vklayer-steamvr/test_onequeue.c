// Unit test of quest1_onequeue.h: which programs, and what is taken out of the driver's answers.
// Build: gcc -std=gnu11 -O2 -I<Vulkan-Headers>/include test_onequeue.c -o test_onequeue
#undef NDEBUG
#include "quest1_onequeue.h"

#include <assert.h>
#include <stdio.h>

int main(void)
{
	assert(onequeue_wanted("steamwebhelper") && onequeue_wanted("vrwebhelper"));
	assert(!onequeue_wanted("vrcompositor") && !onequeue_wanted("steam") && !onequeue_wanted(NULL));

	VkQueueFamilyProperties f = {VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_PROTECTED_BIT, 3, 48, {1, 1, 1}};
	onequeue_family(&f);
	assert(f.queueCount == 1 && f.queueFlags == (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT) && f.timestampValidBits == 48);
	f.queueCount = 0;
	onequeue_family(&f);
	assert(f.queueCount == 0);

	VkPhysicalDeviceMultiviewFeatures last = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES, NULL, VK_TRUE, VK_FALSE, VK_FALSE};
	VkPhysicalDeviceVulkan11Features v11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &last};
	v11.protectedMemory = v11.multiview = VK_TRUE;
	VkPhysicalDeviceProtectedMemoryFeatures prot = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES, &v11, VK_TRUE};
	VkPhysicalDeviceFeatures2 all = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &prot, {.samplerAnisotropy = VK_TRUE}};
	onequeue_features(&all);
	assert(!prot.protectedMemory && !v11.protectedMemory && v11.multiview && last.multiview && all.features.samplerAnisotropy);
	assert(prot.pNext == &v11 && v11.pNext == &last);
	onequeue_features(NULL);
	puts("ok");
	return 0;
}
