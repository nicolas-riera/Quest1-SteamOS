// quest1_onequeue.h: Steam's and SteamVR's browsers see one queue, without protected memory.
//
// ANGLE makes a Vulkan device with a queue for each of its three priorities, and protected ones where the driver has protected memory. For
// each queue the Adreno driver takes 4 MB of GPU memory, and for a protected one 4.06 MB of the secure memory on top (kgsl's list, usage
// vk_queue, 2026-12-27): 24 MB in Steam's browser process and 24 in its GPU process, pinned and in no swap. Only one of them is ever used:
// no page of Steam's asks for another priority or for a protected context. With one queue ANGLE puts all three priorities on it.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <vulkan/vulkan.h>

//! Whether the program is one of the browsers (steamwebhelper with its GPU process, vrwebhelper).
static inline bool onequeue_wanted(const char *program)
{
	return program && (!strcmp(program, "steamwebhelper") || !strcmp(program, "vrwebhelper"));
}

static inline void onequeue_family(VkQueueFamilyProperties *f)
{
	if (f->queueCount > 1)
		f->queueCount = 1;
	f->queueFlags &= ~(VkQueueFlags)VK_QUEUE_PROTECTED_BIT;
}

//! What the driver answered in a chain of feature structures: no protected memory.
static inline void onequeue_features(void *chain)
{
	struct __attribute__((may_alias)) link { // the structures of a chain are of other types
		VkStructureType sType;
		struct link *pNext;
	};
	for (struct link *p = chain; p; p = p->pNext) {
		if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROTECTED_MEMORY_FEATURES)
			((VkPhysicalDeviceProtectedMemoryFeatures *)p)->protectedMemory = VK_FALSE;
		if (p->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES)
			((VkPhysicalDeviceVulkan11Features *)p)->protectedMemory = VK_FALSE;
	}
}
