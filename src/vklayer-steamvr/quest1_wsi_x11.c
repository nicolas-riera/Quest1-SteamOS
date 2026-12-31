// quest1_wsi_x11: X11 presentation for Vulkan apps on the Quest 1 Adreno blob (libhybris).
//
// The Android Vulkan loader under libhybris only has Android/Wayland WSI, so X11 clients (the Steam
// webhelper's ANGLE Vulkan backend, vkcube...) cannot present. This implements VK_KHR_xcb_surface,
// VK_KHR_xlib_surface and VK_KHR_swapchain for those surfaces with a CPU copy, like Mesa's software
// X11 WSI:
//   - swapchain images are ordinary optimal-tiled device images (plus TRANSFER_SRC usage);
//   - vkQueuePresentKHR submits a pre-recorded copy into a host-visible buffer (waiting on the
//     app's semaphores) and hands the image to a per-swapchain thread, which waits for the copy,
//     pushes the pixels to the window (MIT-SHM, or PutImage strips) and syncs with the X server;
//   - vkAcquireNextImageKHR returns an image whose copy and upload are done and signals the
//     semaphore/fence with an empty submission on the device's first queue.
// Queue submissions of the application go through a mutex because acquire submits on a queue
// the application does not pass in.
// Everything else (Wayland surfaces, other devices) passes through. Enabled by QUEST1_VKSHIM_WSI=1.
#define _GNU_SOURCE
#define VK_USE_PLATFORM_XCB_KHR
#define VK_USE_PLATFORM_XLIB_KHR
#include "quest1_wsi.h"

#include <xcb/shm.h>
#include <xcb/xcb.h>

#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "../q1desktop/q1frames.h"
#include "quest1_damage.h"

#define LOG(...) fprintf(stderr, "quest1_wsi: " __VA_ARGS__)

const char *const wsi_instance_exts[] = {VK_KHR_XCB_SURFACE_EXTENSION_NAME, VK_KHR_XLIB_SURFACE_EXTENSION_NAME};
const unsigned wsi_instance_ext_count = 2;

int wsi_enabled(void)
{
	static int v = -1;
	if (v < 0) {
		const char *e = getenv("QUEST1_VKSHIM_WSI");
		v = e && atoi(e) > 0;
	}
	return v;
}

static PFN_vkGetInstanceProcAddr gipa_down;
static VkInstance g_instance;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER; // object lists
static pthread_mutex_t q_lock = PTHREAD_MUTEX_INITIALIZER; // queue external synchronization

void wsi_set_down(PFN_vkGetInstanceProcAddr gipa) { gipa_down = gipa; }
void wsi_instance_created(VkInstance instance)
{
	if (!g_instance)
		g_instance = instance;
}

// instance-level commands of the next element, for objects that are not ours
#define DOWN(type, name) ((type)gipa_down(g_instance, name))

// --- devices --------------------------------------------------------------------------------------

struct dev {
	VkDevice device;
	VkPhysicalDevice pd;
	VkPhysicalDeviceMemoryProperties mp;
	uint32_t qfam;
	VkQueue queue;
	PFN_vkGetDeviceProcAddr gdpa;
#define DEVFN(n) PFN_vk##n n
	DEVFN(DestroyDevice);
	DEVFN(GetDeviceQueue);
	DEVFN(QueueSubmit);
	DEVFN(CreateImage);
	DEVFN(DestroyImage);
	DEVFN(GetImageMemoryRequirements);
	DEVFN(BindImageMemory);
	DEVFN(CreateBuffer);
	DEVFN(DestroyBuffer);
	DEVFN(GetBufferMemoryRequirements);
	DEVFN(BindBufferMemory);
	DEVFN(AllocateMemory);
	DEVFN(FreeMemory);
	DEVFN(MapMemory);
	DEVFN(InvalidateMappedMemoryRanges);
	DEVFN(CreateCommandPool);
	DEVFN(DestroyCommandPool);
	DEVFN(AllocateCommandBuffers);
	DEVFN(BeginCommandBuffer);
	DEVFN(EndCommandBuffer);
	DEVFN(CmdPipelineBarrier);
	DEVFN(CmdCopyImageToBuffer);
	DEVFN(CreateFence);
	DEVFN(DestroyFence);
	DEVFN(WaitForFences);
	DEVFN(ResetFences);
	DEVFN(QueueWaitIdle);
	DEVFN(GetMemoryFdKHR); // only with VK_KHR_external_memory_fd enabled (direct frames)
#undef DEVFN
	// submission throttle (QUEST1_VKSHIM_MAX_INFLIGHT): fences of the markers still in flight, oldest first
	pthread_mutex_t tlock;
	VkFence tf[16];
	unsigned th, tc;
	struct dev *next;
};
static struct dev *devices;

// queue commands of the next element (the same for every device of the driver)
static PFN_vkQueueSubmit down_QueueSubmit;
static PFN_vkQueueWaitIdle down_QueueWaitIdle;
static PFN_vkQueueBindSparse down_QueueBindSparse;
static PFN_vkQueuePresentKHR down_QueuePresentKHR;

void wsi_device_created(VkInstance instance, VkPhysicalDevice pd, const VkDeviceCreateInfo *ci, VkDevice device,
                        PFN_vkGetDeviceProcAddr gdpa)
{
	if (getenv("QUEST1_VKSHIM_DEBUG"))
		LOG("device %p created on physical device %p (instance %p)\n", (void *)device, (void *)pd,
		    (void *)instance);
	struct dev *d = calloc(1, sizeof(*d));
	d->device = device;
	d->pd = pd;
	d->gdpa = gdpa;
	((PFN_vkGetPhysicalDeviceMemoryProperties)gipa_down(instance, "vkGetPhysicalDeviceMemoryProperties"))(pd, &d->mp);
#define L(n) d->n = (PFN_vk##n)gdpa(device, "vk" #n)
	L(DestroyDevice);
	L(GetDeviceQueue);
	L(QueueSubmit);
	L(CreateImage);
	L(DestroyImage);
	L(GetImageMemoryRequirements);
	L(BindImageMemory);
	L(CreateBuffer);
	L(DestroyBuffer);
	L(GetBufferMemoryRequirements);
	L(BindBufferMemory);
	L(AllocateMemory);
	L(FreeMemory);
	L(MapMemory);
	L(InvalidateMappedMemoryRanges);
	L(CreateCommandPool);
	L(DestroyCommandPool);
	L(AllocateCommandBuffers);
	L(BeginCommandBuffer);
	L(EndCommandBuffer);
	L(CmdPipelineBarrier);
	L(CmdCopyImageToBuffer);
	L(CreateFence);
	L(DestroyFence);
	L(WaitForFences);
	L(ResetFences);
	L(QueueWaitIdle);
#undef L
	for (uint32_t i = 0; i < ci->enabledExtensionCount; i++)
		if (strcmp(ci->ppEnabledExtensionNames[i], VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME) == 0)
			d->GetMemoryFdKHR = (PFN_vkGetMemoryFdKHR)gdpa(device, "vkGetMemoryFdKHR");
	pthread_mutex_init(&d->tlock, NULL);
	d->qfam = ci->queueCreateInfoCount ? ci->pQueueCreateInfos[0].queueFamilyIndex : 0;
	// ANGLE creates its queue with VK_DEVICE_QUEUE_CREATE_PROTECTED_BIT when the device supports
	// protected memory; such queues are only returned by vkGetDeviceQueue2 with the same flags
	// (vkGetDeviceQueue gives NULL, and the Android loader then crashes on it)
	VkDeviceQueueCreateFlags qflags = ci->queueCreateInfoCount ? ci->pQueueCreateInfos[0].flags : 0;
	PFN_vkGetDeviceQueue2 gdq2 = (PFN_vkGetDeviceQueue2)gdpa(device, "vkGetDeviceQueue2");
	if (qflags && gdq2) {
		VkDeviceQueueInfo2 qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_INFO_2, NULL, qflags, d->qfam, 0};
		gdq2(device, &qi, &d->queue);
	} else {
		d->GetDeviceQueue(device, d->qfam, 0, &d->queue);
	}
	if (getenv("QUEST1_VKSHIM_DEBUG"))
		LOG("presentation queue %p (family %u, flags 0x%x)\n", (void *)d->queue, d->qfam, qflags);
	pthread_mutex_lock(&g_lock);
	if (!down_QueueSubmit) {
		down_QueueSubmit = d->QueueSubmit;
		down_QueueWaitIdle = d->QueueWaitIdle;
		down_QueueBindSparse = (PFN_vkQueueBindSparse)gdpa(device, "vkQueueBindSparse");
		down_QueuePresentKHR = (PFN_vkQueuePresentKHR)gdpa(device, "vkQueuePresentKHR");
	}
	d->next = devices;
	devices = d;
	pthread_mutex_unlock(&g_lock);
}

static struct dev *find_dev(VkDevice device)
{
	pthread_mutex_lock(&g_lock);
	struct dev *d = devices;
	while (d && d->device != device)
		d = d->next;
	pthread_mutex_unlock(&g_lock);
	return d;
}

static VKAPI_ATTR void VKAPI_CALL hook_DestroyDevice(VkDevice device, const VkAllocationCallbacks *alloc)
{
	shim_device_destroyed(device);
	pthread_mutex_lock(&g_lock);
	struct dev **pp = &devices, *d = NULL;
	while (*pp && (*pp)->device != device)
		pp = &(*pp)->next;
	if (*pp) {
		d = *pp;
		*pp = d->next;
	}
	pthread_mutex_unlock(&g_lock);
	if (!d) { // not created through us
		DOWN(PFN_vkDestroyDevice, "vkDestroyDevice")(device, alloc);
		return;
	}
	if (d->tc) {
		d->QueueWaitIdle(d->queue);
		for (unsigned i = 0; i < d->tc; i++)
			d->DestroyFence(device, d->tf[(d->th + i) % 16], NULL);
	}
	d->DestroyDevice(device, alloc);
	free(d);
}

// --- submission throttle (QUEST1_VKSHIM_MAX_INFLIGHT=N, set by steam-webhelper-gpu) ---------------------------------
// Steam's CEF GPU process runs on the low-priority ring, behind vrcompositor, and nothing held its submissions back:
// while a page animated, 17-20 of its batches waited in the kernel (several frames: Steam reacted seconds late), and
// ANGLE, which frees its per-frame buffers once the GPU is done with them, held up to ~700 MB more GPU memory (the
// headset froze twice when that ran the RAM out, 2026-11-08). Here every submission is followed by an empty one with a
// fence of ours; with N of those in flight, the next submission first waits for the oldest. Chromium then draws
// frames as fast as the GPU finishes them, not faster.
static int max_inflight(void)
{
	static int n = -1;
	if (n < 0) {
		const char *e = getenv("QUEST1_VKSHIM_MAX_INFLIGHT");
		n = e ? atoi(e) : 0;
		if (n < 0 || n > 15)
			n = 0;
	}
	return n;
}

static struct dev *dev_of_queue(VkQueue q)
{
	pthread_mutex_lock(&g_lock);
	struct dev *d = devices;
	while (d && d->queue != q)
		d = d->next;
	pthread_mutex_unlock(&g_lock);
	return d;
}

//! A fence waited for until it signals (or the device is lost): the blob returns VK_TIMEOUT at once for UINT64_MAX.
//! (2026-12-12 review: the present thread and destroy_sc passed UINT64_MAX, so they read the buffer, freed the image
//! for the next acquire, or destroyed it, without the GPU copy being done.)
//! steps: how many 100 ms waits at most (0: no limit).
static VkResult wait_fence_steps(struct dev *d, VkFence f, unsigned steps)
{
	VkResult r;
	unsigned n = 0;
	do
		r = d->WaitForFences(d->device, 1, &f, VK_TRUE, 100000000ull);
	while (r == VK_TIMEOUT && (!steps || ++n < steps));
	return r;
}

//! Wait (outside the queue lock) until fewer than max markers are in flight; returns a reset fence for the next one.
static VkFence throttle_wait(struct dev *d, int max)
{
	VkFence f = VK_NULL_HANDLE;
	pthread_mutex_lock(&d->tlock);
	while (d->tc >= (unsigned)max) {
		VkFence old = d->tf[d->th];
		// the blob returns VK_TIMEOUT at once for UINT64_MAX: wait in finite steps
		VkResult r;
		do
			r = d->WaitForFences(d->device, 1, &old, VK_TRUE, 100000000ull);
		while (r == VK_TIMEOUT);
		d->th = (d->th + 1) % 16;
		d->tc--;
		if (f == VK_NULL_HANDLE && r == VK_SUCCESS && d->ResetFences(d->device, 1, &old) == VK_SUCCESS)
			f = old;
		else
			d->DestroyFence(d->device, old, NULL);
	}
	pthread_mutex_unlock(&d->tlock);
	if (f == VK_NULL_HANDLE) {
		VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
		if (d->CreateFence(d->device, &fci, NULL, &f) != VK_SUCCESS)
			f = VK_NULL_HANDLE;
	}
	return f;
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_QueueSubmit(VkQueue q, uint32_t n, const VkSubmitInfo *s, VkFence f)
{
	int max = max_inflight();
	struct dev *d = max ? dev_of_queue(q) : NULL;
	VkFence marker = d ? throttle_wait(d, max) : VK_NULL_HANDLE;
	pthread_mutex_lock(&q_lock);
	VkResult r = down_QueueSubmit(q, n, s, f);
	if (marker != VK_NULL_HANDLE && (r != VK_SUCCESS || down_QueueSubmit(q, 0, NULL, marker) != VK_SUCCESS)) {
		d->DestroyFence(d->device, marker, NULL);
		marker = VK_NULL_HANDLE;
	}
	pthread_mutex_unlock(&q_lock);
	if (marker != VK_NULL_HANDLE) {
		pthread_mutex_lock(&d->tlock);
		if (d->tc < 16) { // concurrent submitters can overshoot max a little; never the array
			d->tf[(d->th + d->tc) % 16] = marker;
			d->tc++;
			marker = VK_NULL_HANDLE;
		}
		pthread_mutex_unlock(&d->tlock);
		if (marker != VK_NULL_HANDLE) {
			pthread_mutex_lock(&q_lock); // never reached in practice; the fence must not be destroyed while pending
			down_QueueWaitIdle(q);
			pthread_mutex_unlock(&q_lock);
			d->DestroyFence(d->device, marker, NULL);
		}
	}
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_QueueWaitIdle(VkQueue q)
{
	pthread_mutex_lock(&q_lock);
	VkResult r = down_QueueWaitIdle(q);
	pthread_mutex_unlock(&q_lock);
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_QueueBindSparse(VkQueue q, uint32_t n, const VkBindSparseInfo *b, VkFence f)
{
	pthread_mutex_lock(&q_lock);
	VkResult r = down_QueueBindSparse(q, n, b, f);
	pthread_mutex_unlock(&q_lock);
	return r;
}

#include "quest1_wsi_x11_surfaces.c"

// FEX exports its own malloc. A thread started from a Vulkan call can exit before that
// allocator has set the thread up, and the exit destructor then faults. One allocation the
// compiler cannot drop initializes the thread. Harmless when the process is not under FEX.
static void wsi_thread_alloc_init(void)
{
	void *p = malloc(64);
	if (p) {
		*(volatile char *)p = 1;
		free(p);
	}
}

#include "quest1_wsi_x11_frames.c"
#include "quest1_wsi_x11_swapchains.c"
#include "quest1_wsi_x11_trace.c"

// --- dispatch -------------------------------------------------------------------------------------

PFN_vkVoidFunction wsi_proc(const char *name)
{
	if (!wsi_enabled() || strncmp(name, "vk", 2) != 0)
		return NULL;
	static const struct {
		const char *name;
		PFN_vkVoidFunction fn;
	} table[] = {
#define H(n) {"vk" #n, (PFN_vkVoidFunction)hook_##n}
	    H(CreateXcbSurfaceKHR),
	    H(CreateXlibSurfaceKHR),
	    H(DestroySurfaceKHR),
	    H(GetPhysicalDeviceXcbPresentationSupportKHR),
	    H(GetPhysicalDeviceXlibPresentationSupportKHR),
	    H(GetPhysicalDeviceSurfaceSupportKHR),
	    H(GetPhysicalDeviceSurfaceCapabilitiesKHR),
	    H(GetPhysicalDeviceSurfaceCapabilities2KHR),
	    H(GetPhysicalDeviceSurfaceFormatsKHR),
	    H(GetPhysicalDeviceSurfaceFormats2KHR),
	    H(GetPhysicalDeviceSurfacePresentModesKHR),
	    H(GetPhysicalDevicePresentRectanglesKHR),
	    H(GetDeviceGroupSurfacePresentModesKHR),
	    H(CreateSwapchainKHR),
	    H(DestroySwapchainKHR),
	    H(GetSwapchainImagesKHR),
	    H(AcquireNextImageKHR),
	    H(AcquireNextImage2KHR),
	    H(QueuePresentKHR),
	    H(QueueSubmit),
	    H(QueueWaitIdle),
	    H(QueueBindSparse),
	    H(DestroyDevice),
#undef H
	};
	for (unsigned i = 0; i < sizeof(table) / sizeof(table[0]); i++)
		if (strcmp(name, table[i].name) == 0)
			return table[i].fn;
	static const struct {
		const char *name;
		PFN_vkVoidFunction fn;
	} trace[] = {
#define T(n) {"vk" #n, (PFN_vkVoidFunction)trace_##n}
	    T(CreateImageView), T(CreateFramebuffer), T(CmdBeginRenderPass), T(CmdBlitImage),
	    T(CmdCopyImage),    T(CmdResolveImage),   T(CmdClearColorImage),
#undef T
	};
	if (getenv("QUEST1_VKSHIM_TRACE"))
		for (unsigned i = 0; i < sizeof(trace) / sizeof(trace[0]); i++)
			if (strcmp(name, trace[i].name) == 0)
				return trace[i].fn;
	return NULL;
}
