// quest1_rate.h: the refresh rate vrcompositor asks for (docs/direct-scanout.md, "90 Hz").
//
// SteamVR's refresh rate setting reaches vrcompositor's CVulkanDisplay as a mode of the display: it takes the one whose rate is
// closest among those vkGetDisplayModePropertiesKHR gave it, and names it at each vkQueuePresentKHR in a structure of its own
// (read in 2.19.3's present, 0xc5128: sType 1000002102, pNext, the VkDisplayModeKHR). It makes no new swapchain. So the layer
// reads the mode there and says its rate to Monado with each frame (q1d_msg::hz), and Monado changes the panels' (quest1_refresh.h).
// A SteamVR that does not name one leaves them at their rate.
//
// No Vulkan calls in here: test_rate.c checks it on the PC.
#pragma once
#include <stdint.h>

#define Q1_STYPE_PRESENT_MODE 1000002102u

struct q1_present_mode_info
{
	uint32_t sType;
	const void *pNext;
	uint64_t mode;
};

//! The mode's handle in a present's pNext chain, 0: none
static inline uint64_t q1_present_mode(const void *chain)
{
	for (const struct q1_present_mode_info *p = chain; p; p = p->pNext)
		if (p->sType == Q1_STYPE_PRESENT_MODE)
			return p->mode;
	return 0;
}
