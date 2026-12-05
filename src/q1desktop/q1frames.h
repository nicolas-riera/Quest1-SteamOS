// q1frames: the frames of an X11 Vulkan app handed to q1apps on the GPU, without X (docs/desktop.md, "Chromium: the GPU
// and hardware video"). Shared by the X11 WSI of our Vulkan shim (src/vklayer-steamvr/quest1_wsi_x11.c, the client,
// QUEST1_WSI_DIRECT=1) and q1apps (src/q1desktop/q1apps.cpp, the server). C and C++.
//
// The WSI's swapchain images are exportable (dedicated, mutable-format so not compressed). When q1apps listens, a
// swapchain connects (SOCK_SEQPACKET, abstract name below) and sends HELLO with one OPAQUE_FD per image (SCM_RIGHTS);
// q1apps makes the same images on them and answers ACCEPT (index 1) or refuses (index 0). From then on the WSI sends
// FRAME i once image i, presented, is in TRANSFER_SRC_OPTIMAL, instead of drawing the window through X, and lets the
// app have image i again only after q1apps sends DONE i (q1apps gives it to SteamVR as the overlay's texture, or
// copies it into its own when it composes several windows). If q1apps goes away the WSI draws through X again and
// tries to reconnect now and then.
#pragma once
#include <stdint.h>

#define Q1F_SOCKET "quest1-apps-frames" // abstract: Flatpak apps share the network namespace, so they see it
#define Q1F_VERSION 2
#define Q1F_MAX_BUFFERS 8

enum { Q1F_HELLO = 1, Q1F_ACCEPT = 2, Q1F_FRAME = 3, Q1F_DONE = 4 };

struct q1f_hello {
	uint32_t type, version;
	uint32_t window;          // the X window the swapchain presents to
	uint32_t width, height;   // of the images (2D, one layer and level, optimal tiling)
	uint32_t format;          // VkFormat (B8G8R8A8 UNORM or SRGB)
	uint32_t count;           // images, one fd each
	uint32_t memory_type;     // their VkDeviceMemory's type index (same physical device on both sides)
	uint32_t usage, flags;    // their VkImageUsageFlags and VkImageCreateFlags
	uint64_t size;            // their allocation size
};

struct q1f_msg {
	uint32_t type, index; // ACCEPT (index: 1 accepted, 0 refused), FRAME, DONE
};
