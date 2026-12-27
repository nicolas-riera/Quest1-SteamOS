// test_wsi_x11: present through quest1_vkshim's X11 WSI and check the window contents.
// Resolves everything through dlopen("libvulkan.so.1") + vkGetInstanceProcAddr like ANGLE/volk.
//   QUEST1_VKSHIM_WSI=1 QUEST1_VKSHIM_LAYER=none LD_LIBRARY_PATH=<shim dir>
//   LD_PRELOAD=/opt/hybris/lib/libbionictls.so DISPLAY=:2 ./test_wsi_x11 [frames] [reload|unused]
// Clears each frame to a different color, then reads the window back with GetImage.
// unused: also, that a swapchain that never presented gives the memory of its free images back once its window is gone (12 s),
// and no other does. As a program named steamwebhelper: windows share their first image until they show something, and have their own after that.
#define _GNU_SOURCE
#define VK_USE_PLATFORM_XCB_KHR
#include <vulkan/vulkan.h>
#include <xcb/xcb.h>

#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CHECK(x)                                                                                                       \
	do {                                                                                                           \
		VkResult r_ = (x);                                                                                     \
		if (r_ < 0) {                                                                                          \
			fprintf(stderr, "FAIL %s = %d (line %d)\n", #x, r_, __LINE__);                               \
			exit(1);                                                                                       \
		}                                                                                                      \
	} while (0)

static PFN_vkGetInstanceProcAddr gipa;
static VkInstance inst;
static VkDevice dev;
#define IF(n) PFN_vk##n n = (PFN_vk##n)gipa(inst, "vk" #n)
#define DF(n) PFN_vk##n n = (PFN_vk##n)gdpa(dev, "vk" #n)

static double now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

//! Clears a swapchain's image, waits for the GPU and presents it.
static VkResult paint(PFN_vkGetDeviceProcAddr gdpa, VkQueue q, VkCommandBuffer cmd, VkSwapchainKHR sc, VkImage image, uint32_t idx)
{
	DF(BeginCommandBuffer);
	DF(EndCommandBuffer);
	DF(CmdPipelineBarrier);
	DF(CmdClearColorImage);
	DF(QueueSubmit);
	DF(QueueWaitIdle);
	DF(QueuePresentKHR);
	VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	VkImageSubresourceRange rng = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
	VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
	                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image, rng};
	VkClearColorValue col = {{0, 1, 0, 1}};
	CHECK(BeginCommandBuffer(cmd, &bi));
	CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
	CmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &col, 1, &rng);
	b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	b.dstAccessMask = 0;
	b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
	CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &b);
	CHECK(EndCommandBuffer(cmd));
	VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cmd, 0, NULL};
	CHECK(QueueSubmit(q, 1, &si, VK_NULL_HANDLE));
	CHECK(QueueWaitIdle(q));
	VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, NULL, 0, NULL, 1, &sc, &idx, NULL};
	return QueuePresentKHR(q, &pi);
}

int main(int argc, char **argv)
{
	int frames = argc > 1 ? atoi(argv[1]) : 120;
	const uint32_t W = 640, H = 400;
	void *lib = dlopen("libvulkan.so.1", RTLD_NOW);
	if (!lib) {
		fprintf(stderr, "%s\n", dlerror());
		return 1;
	}
	gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
	if (argc > 2 && strcmp(argv[2], "reload") == 0) {
		// like Chromium: GPU info collection creates and destroys an instance and unloads Vulkan,
		// then ANGLE loads it again
		VkInstanceCreateInfo ci0 = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
		CHECK(((PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance"))(&ci0, NULL, &inst));
		((PFN_vkDestroyInstance)gipa(inst, "vkDestroyInstance"))(inst, NULL);
		dlclose(lib);
		lib = dlopen("libvulkan.so.1", RTLD_NOW);
		gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
		printf("reloaded\n");
	}

	const char *iexts[] = {"VK_KHR_surface", "VK_KHR_xcb_surface"};
	VkApplicationInfo ai = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "test_wsi_x11", 1, NULL, 0, VK_API_VERSION_1_1};
	VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &ai, 0, NULL, 2, iexts};
	CHECK(((PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance"))(&ici, NULL, &inst));
	IF(EnumeratePhysicalDevices);
	IF(CreateDevice);
	IF(CreateXcbSurfaceKHR);
	IF(GetPhysicalDeviceSurfaceCapabilitiesKHR);
	IF(GetPhysicalDeviceSurfaceFormatsKHR);
	IF(GetPhysicalDeviceSurfaceSupportKHR);
	IF(DestroySurfaceKHR);
	IF(DestroyInstance);
	PFN_vkGetDeviceProcAddr gdpa = (PFN_vkGetDeviceProcAddr)gipa(inst, "vkGetDeviceProcAddr");
	uint32_t n = 1;
	VkPhysicalDevice pd;
	CHECK(EnumeratePhysicalDevices(inst, &n, &pd));

	xcb_connection_t *c = xcb_connect(NULL, NULL);
	if (xcb_connection_has_error(c)) {
		fprintf(stderr, "no X\n");
		return 1;
	}
	xcb_screen_t *scr = xcb_setup_roots_iterator(xcb_get_setup(c)).data;
	xcb_window_t win = xcb_generate_id(c);
	xcb_create_window(c, XCB_COPY_FROM_PARENT, win, scr->root, 0, 0, W, H, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
	                  scr->root_visual, 0, NULL);
	xcb_map_window(c, win);
	xcb_flush(c);

	VkSurfaceKHR surf;
	VkXcbSurfaceCreateInfoKHR sci = {VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR, NULL, 0, c, win};
	CHECK(CreateXcbSurfaceKHR(inst, &sci, NULL, &surf));
	VkBool32 sup = 0;
	CHECK(GetPhysicalDeviceSurfaceSupportKHR(pd, 0, surf, &sup));
	VkSurfaceCapabilitiesKHR caps;
	CHECK(GetPhysicalDeviceSurfaceCapabilitiesKHR(pd, surf, &caps));
	VkSurfaceFormatKHR fmts[8];
	n = 8;
	CHECK(GetPhysicalDeviceSurfaceFormatsKHR(pd, surf, &n, fmts));
	printf("support %u, extent %ux%u, images %u..%u, %u formats (first %d)\n", sup, caps.currentExtent.width,
	       caps.currentExtent.height, caps.minImageCount, caps.maxImageCount, n, fmts[0].format);

	float prio = 1;
	VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &prio};
	const char *dexts[] = {"VK_KHR_swapchain"};
	VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0, 1, &qci, 0, NULL, 1, dexts, NULL};
	CHECK(CreateDevice(pd, &dci, NULL, &dev));
	DF(GetDeviceQueue);
	DF(CreateSwapchainKHR);
	DF(GetSwapchainImagesKHR);
	DF(AcquireNextImageKHR);
	DF(QueuePresentKHR);
	DF(DestroySwapchainKHR);
	DF(CreateCommandPool);
	DF(AllocateCommandBuffers);
	DF(BeginCommandBuffer);
	DF(EndCommandBuffer);
	DF(CmdPipelineBarrier);
	DF(CmdClearColorImage);
	DF(QueueSubmit);
	DF(CreateSemaphore);
	DF(CreateFence);
	DF(WaitForFences);
	DF(ResetFences);
	DF(DeviceWaitIdle);
	DF(DestroyDevice);
	DF(ResetCommandBuffer);
	VkQueue q;
	GetDeviceQueue(dev, 0, 0, &q);

	VkSwapchainCreateInfoKHR swci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
	swci.surface = surf;
	swci.minImageCount = 3;
	swci.imageFormat = fmts[0].format;
	swci.imageColorSpace = fmts[0].colorSpace;
	swci.imageExtent = caps.currentExtent;
	swci.imageArrayLayers = 1;
	swci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	swci.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
	swci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	swci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
	swci.clipped = VK_TRUE;
	VkSwapchainKHR sc;
	CHECK(CreateSwapchainKHR(dev, &swci, NULL, &sc));
	VkImage imgs[8];
	n = 8;
	CHECK(GetSwapchainImagesKHR(dev, sc, &n, imgs));

	VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL,
	                               VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0};
	VkCommandPool pool;
	CHECK(CreateCommandPool(dev, &pci, NULL, &pool));
	VkCommandBuffer cmd;
	VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, pool,
	                                   VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
	CHECK(AllocateCommandBuffers(dev, &cai, &cmd));
	VkSemaphoreCreateInfo semci = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
	VkSemaphore acq, done;
	CHECK(CreateSemaphore(dev, &semci, NULL, &acq));
	CHECK(CreateSemaphore(dev, &semci, NULL, &done));
	VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, VK_FENCE_CREATE_SIGNALED_BIT};
	VkFence fence;
	CHECK(CreateFence(dev, &fci, NULL, &fence));

	if (argc > 2 && strcmp(argv[2], "unused") == 0) {
		// 0: never acquired, window destroyed; 1: the same, its window stays; 2: one image acquired, as Steam does, window destroyed;
		// 3: one image presented, window destroyed
		const int park = strcmp(program_invocation_short_name, "steamwebhelper") == 0;
		const VkResult want[4] = {VK_ERROR_OUT_OF_DATE_KHR, VK_SUCCESS, VK_ERROR_OUT_OF_DATE_KHR, park ? VK_ERROR_OUT_OF_DATE_KHR : VK_SUCCESS};
		xcb_window_t w[4];
		VkSurfaceKHR us[4];
		VkSwapchainKHR uc[4];
		VkImage ui[4][8];
		uint32_t idx, held = 0;
		for (int k = 0; k < 4; k++) {
			w[k] = xcb_generate_id(c);
			xcb_create_window(c, XCB_COPY_FROM_PARENT, w[k], scr->root, 0, 0, W, H, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
			                  scr->root_visual, 0, NULL);
			xcb_flush(c);
			sci.window = w[k];
			CHECK(CreateXcbSurfaceKHR(inst, &sci, NULL, &us[k]));
			VkSwapchainCreateInfoKHR u = swci;
			u.surface = us[k];
			CHECK(CreateSwapchainKHR(dev, &u, NULL, &uc[k]));
			n = 8;
			CHECK(GetSwapchainImagesKHR(dev, uc[k], &n, ui[k]));
		}
		CHECK(AcquireNextImageKHR(dev, uc[2], 0, VK_NULL_HANDLE, VK_NULL_HANDLE, &held));
		CHECK(AcquireNextImageKHR(dev, uc[3], 0, VK_NULL_HANDLE, VK_NULL_HANDLE, &idx));
		VkResult shown = paint(gdpa, q, cmd, uc[3], ui[3][idx], idx);
		sleep(1); // the picture reaches window 3 before that goes
		xcb_destroy_window(c, w[0]);
		xcb_destroy_window(c, w[2]);
		xcb_destroy_window(c, w[3]);
		xcb_flush(c);
		sleep(12);
		int bad = shown < 0;
		for (int k = 0; k < 4; k++) {
			VkResult got = AcquireNextImageKHR(dev, uc[k], 0, VK_NULL_HANDLE, VK_NULL_HANDLE, &idx);
			printf("unused %d: acquire %d, %s\n", k, got, got == want[k] ? "ok" : "FAIL");
			bad |= got != want[k];
			if (k == 2) { // the image that it had is drawn into and presented all the same
				got = paint(gdpa, q, cmd, uc[k], ui[k][held], held);
				printf("unused %d: present %d, %s\n", k, got, got == VK_ERROR_OUT_OF_DATE_KHR ? "ok" : "FAIL");
				bad |= got != VK_ERROR_OUT_OF_DATE_KHR;
			}
			DestroySwapchainKHR(dev, uc[k], NULL);
			DestroySurfaceKHR(inst, us[k], NULL);
		}
		if (park) { // a window that stays: its first frame is seen, its next swapchain goes on as any other
			sci.window = w[1];
			VkSurfaceKHR s1;
			CHECK(CreateXcbSurfaceKHR(inst, &sci, NULL, &s1));
			VkSwapchainCreateInfoKHR u = swci;
			u.surface = s1;
			VkSwapchainKHR now1 = VK_NULL_HANDLE;
			for (int turn = 0; turn < 2; turn++) {
				u.oldSwapchain = now1;
				VkSwapchainKHR made;
				CHECK(CreateSwapchainKHR(dev, &u, NULL, &made));
				if (now1)
					DestroySwapchainKHR(dev, now1, NULL);
				now1 = made;
				n = 8;
				CHECK(GetSwapchainImagesKHR(dev, now1, &n, ui[1]));
				CHECK(AcquireNextImageKHR(dev, now1, 0, VK_NULL_HANDLE, VK_NULL_HANDLE, &idx));
				CHECK(paint(gdpa, q, cmd, now1, ui[1][idx], idx));
				sleep(1);
				const VkResult got = AcquireNextImageKHR(dev, now1, 0, VK_NULL_HANDLE, VK_NULL_HANDLE, &idx), due = turn ? VK_SUCCESS : VK_ERROR_OUT_OF_DATE_KHR;
				printf("park, swapchain %d: after its first frame %d, %s\n", turn, got, got == due ? "ok" : "FAIL");
				bad |= got != due;
			}
			DestroySwapchainKHR(dev, now1, NULL);
			DestroySurfaceKHR(inst, s1, NULL);
			return bad;
		}
		if (bad)
			return 1;
	}

	VkClearColorValue col = {{0}};
	double t0 = now();
	for (int f = 0; f < frames; f++) {
		uint32_t idx;
		CHECK(AcquireNextImageKHR(dev, sc, UINT64_MAX, acq, VK_NULL_HANDLE, &idx));
		CHECK(WaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX));
		CHECK(ResetFences(dev, 1, &fence));
		ResetCommandBuffer(cmd, 0);
		VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
		BeginCommandBuffer(cmd, &bi);
		VkImageSubresourceRange rng = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
		                          VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		                          VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, imgs[idx], rng};
		CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0,
		                   NULL, 1, &b);
		// last frame: pure red (B8G8R8A8: pixel 0x00ff0000 in the X image)
		if (f == frames - 1)
			col = (VkClearColorValue){{1, 0, 0, 1}};
		else
			col = (VkClearColorValue){{0, (f % 60) / 60.0f, 1 - (f % 60) / 60.0f, 1}};
		CmdClearColorImage(cmd, imgs[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &col, 1, &rng);
		b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		b.dstAccessMask = 0;
		b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
		CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0,
		                   NULL, 1, &b);
		EndCommandBuffer(cmd);
		VkPipelineStageFlags st = VK_PIPELINE_STAGE_TRANSFER_BIT;
		VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 1, &acq, &st, 1, &cmd, 1, &done};
		CHECK(QueueSubmit(q, 1, &si, fence));
		VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, NULL, 1, &done, 1, &sc, &idx, NULL};
		CHECK(QueuePresentKHR(q, &pi));
	}
	DeviceWaitIdle(dev);
	double dt = now() - t0;
	// the presentation thread may still be uploading the last frame: destroying the swapchain joins it
	DestroySwapchainKHR(dev, sc, NULL);
	printf("%d frames in %.2f s = %.1f fps\n", frames, dt, frames / dt);

	xcb_get_image_reply_t *img = xcb_get_image_reply(
	    c, xcb_get_image(c, XCB_IMAGE_FORMAT_Z_PIXMAP, win, W / 2, H / 2, 1, 1, ~0u), NULL);
	uint32_t px = img ? *(uint32_t *)xcb_get_image_data(img) & 0xffffff : 0xdeadbeef;
	printf("center pixel 0x%06x: %s\n", px, px == 0xff0000 ? "PASS" : "FAIL");
	free(img);
	DestroyDevice(dev, NULL);
	DestroySurfaceKHR(inst, surf, NULL);
	DestroyInstance(inst, NULL);
	xcb_disconnect(c);
	return px == 0xff0000 ? 0 : 1;
}
