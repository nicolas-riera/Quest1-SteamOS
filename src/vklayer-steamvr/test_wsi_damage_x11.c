// test_wsi_damage_x11: the X11 WSI's damage copy (quest1_damage.h, issue #36) with an app that gives its changed
// rectangles at present (VK_KHR_incremental_present), on the headset. Run like test_wsi_x11, on a second Xvfb:
//   QUEST1_VKSHIM_WSI=1 QUEST1_VKSHIM_LAYER=none LD_LIBRARY_PATH=<shim dir>
//   LD_PRELOAD=/opt/hybris/lib/libbionictls.so DISPLAY=:2 ./test_wsi_damage_x11      (QUEST1_WSI_NO_SHM=1: without MIT-SHM)
// A: a scene that gains a square a frame, each frame drawn whole and presented with the new square's rectangle (and a
//    rectangle partly outside the image): the window must be the scene, pixel for pixel.
// B: a frame painted green all over but presented with one 8x8 rectangle: only that rectangle may change (the app said
//    the rest did not), which shows the partial copy ran. Without MIT-SHM the WSI copies the rectangle's whole rows
//    ("rows"); a WSI that copies everything makes it all green ("whole"): no error either way (the spec allows it).
// C: the scene again, presented without rectangles: the whole window must be the scene.
// Exits 0 when A and C hold.
#define VK_USE_PLATFORM_XCB_KHR
#include <vulkan/vulkan.h>
#include <xcb/xcb.h>

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) \
	do { \
		VkResult r_ = (x); \
		if (r_ < 0) { \
			fprintf(stderr, "FAIL %s = %d (line %d)\n", #x, r_, __LINE__); \
			exit(1); \
		} \
	} while (0)

static PFN_vkGetInstanceProcAddr gipa;
static VkInstance inst;
static VkDevice dev;
#define IF(n) PFN_vk##n n = (PFN_vk##n)gipa(inst, "vk" #n)
#define DF(n) PFN_vk##n n = (PFN_vk##n)gdpa(dev, "vk" #n)

enum { W = 640, H = 400, SQ = 16, NSQ = 40 };
#define BLUE 0x0000ffu
#define RED 0xff0000u
#define GREEN 0x00ff00u

static int sq_x(int k) { return (k * 37) % (W - SQ); }
static int sq_y(int k) { return (k * 53) % (H - SQ); }

// the scene after n squares, at (x, y)
static uint32_t scene(int n, int x, int y)
{
	for (int k = 0; k < n; k++)
		if (x >= sq_x(k) && x < sq_x(k) + SQ && y >= sq_y(k) && y < sq_y(k) + SQ)
			return RED;
	return BLUE;
}

int main(void)
{
	void *lib = dlopen("libvulkan.so.1", RTLD_NOW);
	if (!lib) {
		fprintf(stderr, "%s\n", dlerror());
		return 1;
	}
	gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
	const char *iexts[] = {"VK_KHR_surface", "VK_KHR_xcb_surface"};
	VkApplicationInfo ai = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "test_wsi_damage_x11", 1, NULL, 0,
	                        VK_API_VERSION_1_1};
	VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &ai, 0, NULL, 2, iexts};
	CHECK(((PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance"))(&ici, NULL, &inst));
	IF(EnumeratePhysicalDevices);
	IF(CreateDevice);
	IF(CreateXcbSurfaceKHR);
	IF(GetPhysicalDeviceSurfaceCapabilitiesKHR);
	IF(GetPhysicalDeviceSurfaceFormatsKHR);
	IF(GetPhysicalDeviceMemoryProperties);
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
	VkSurfaceCapabilitiesKHR caps;
	CHECK(GetPhysicalDeviceSurfaceCapabilitiesKHR(pd, surf, &caps));
	VkSurfaceFormatKHR fmts[8];
	n = 8;
	CHECK(GetPhysicalDeviceSurfaceFormatsKHR(pd, surf, &n, fmts));
	const VkFormat fmt = fmts[0].format;
	const int bgra = fmt == VK_FORMAT_B8G8R8A8_UNORM || fmt == VK_FORMAT_B8G8R8A8_SRGB;
	if (!bgra && fmt != VK_FORMAT_R8G8B8A8_UNORM && fmt != VK_FORMAT_R8G8B8A8_SRGB) {
		fprintf(stderr, "format %d not handled\n", fmt);
		return 1;
	}
	if (caps.currentExtent.width != W || caps.currentExtent.height != H) {
		fprintf(stderr, "extent %ux%u\n", caps.currentExtent.width, caps.currentExtent.height);
		return 1;
	}

	float prio = 1;
	VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &prio};
	const char *dexts[] = {"VK_KHR_swapchain", "VK_KHR_incremental_present"};
	VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, NULL, 0, 1, &qci, 0, NULL, 2, dexts, NULL};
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
	DF(CmdCopyBufferToImage);
	DF(QueueSubmit);
	DF(CreateSemaphore);
	DF(CreateFence);
	DF(WaitForFences);
	DF(ResetFences);
	DF(DeviceWaitIdle);
	DF(ResetCommandBuffer);
	DF(CreateBuffer);
	DF(GetBufferMemoryRequirements);
	DF(AllocateMemory);
	DF(BindBufferMemory);
	DF(MapMemory);
	VkQueue q;
	GetDeviceQueue(dev, 0, 0, &q);

	VkSwapchainCreateInfoKHR swci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
	swci.surface = surf;
	swci.minImageCount = 3;
	swci.imageFormat = fmt;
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

	// a red square's pixels, for vkCmdCopyBufferToImage
	VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, SQ * SQ * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT};
	VkBuffer buf;
	CHECK(CreateBuffer(dev, &bci, NULL, &buf));
	VkMemoryRequirements mr;
	GetBufferMemoryRequirements(dev, buf, &mr);
	VkPhysicalDeviceMemoryProperties mp;
	GetPhysicalDeviceMemoryProperties(pd, &mp);
	uint32_t mt = 0;
	const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	while (mt < mp.memoryTypeCount && !((mr.memoryTypeBits >> mt & 1) && (mp.memoryTypes[mt].propertyFlags & want) == want))
		mt++;
	VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size, mt};
	VkDeviceMemory mem;
	CHECK(AllocateMemory(dev, &mai, NULL, &mem));
	CHECK(BindBufferMemory(dev, buf, mem, 0));
	uint8_t *p;
	CHECK(MapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, (void **)&p));
	for (int i = 0; i < SQ * SQ; i++) {
		p[i * 4 + 0] = bgra ? 0 : 255; // red: B,G,R,A or R,G,B,A
		p[i * 4 + 1] = 0;
		p[i * 4 + 2] = bgra ? 255 : 0;
		p[i * 4 + 3] = 255;
	}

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

	// one frame: the scene of nsq squares (or all green), presented with rects (NULL: none given)
	void frame(int nsq, int green, const VkRectLayerKHR *rects, uint32_t nrects)
	{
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
		CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL,
		                   1, &b);
		VkClearColorValue col = {{0, green ? 1.0f : 0.0f, green ? 0.0f : 1.0f, 1}};
		CmdClearColorImage(cmd, imgs[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &col, 1, &rng);
		if (!green && nsq) {
			VkBufferImageCopy cp[NSQ];
			for (int k = 0; k < nsq; k++)
				cp[k] = (VkBufferImageCopy){0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {sq_x(k), sq_y(k), 0},
				                            {SQ, SQ, 1}};
			VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT,
			                      VK_ACCESS_TRANSFER_WRITE_BIT};
			CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL,
			                   0, NULL);
			CmdCopyBufferToImage(cmd, buf, imgs[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, (uint32_t)nsq, cp);
		}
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
		VkPresentRegionKHR reg = {nrects, rects};
		VkPresentRegionsKHR regs = {VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR, NULL, 1, &reg};
		VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, rects ? &regs : NULL, 1, &done, 1, &sc, &idx, NULL};
		CHECK(QueuePresentKHR(q, &pi));
	}

	// the window's pixels, once every frame has reached it
	uint32_t *window(void)
	{
		CHECK(DeviceWaitIdle(dev));
		static uint32_t px[W * H];
		for (int tries = 0; tries < 2; tries++) { // the presentation thread may still be at the last frame
			struct timespec ts = {0, 100000000};
			nanosleep(&ts, NULL);
		}
		xcb_get_image_reply_t *img =
			xcb_get_image_reply(c, xcb_get_image(c, XCB_IMAGE_FORMAT_Z_PIXMAP, win, 0, 0, W, H, ~0u), NULL);
		if (!img || xcb_get_image_data_length(img) < W * H * 4) {
			fprintf(stderr, "GetImage failed\n");
			exit(1);
		}
		const uint32_t *d = (const uint32_t *)xcb_get_image_data(img);
		for (int i = 0; i < W * H; i++)
			px[i] = d[i] & 0xffffff;
		free(img);
		return px;
	}

	int bad = 0;
	// A
	frame(0, 0, NULL, 0); // the first one whole
	for (int k = 1; k <= NSQ; k++) {
		VkRectLayerKHR r[2] = {{{sq_x(k - 1), sq_y(k - 1)}, {SQ, SQ}, 0}, {{-30, H - 5}, {40, 40}, 0}};
		frame(k, 0, r, 2); // (the second one is half outside the image and holds no change)
	}
	uint32_t *px = window();
	int wrong = 0;
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			wrong += px[y * W + x] != scene(NSQ, x, y);
	printf("A (a square a frame, its rectangle given): %d wrong pixels: %s\n", wrong, wrong ? "FAIL" : "PASS");
	bad |= wrong != 0;

	// B
	VkRectLayerKHR one = {{10, 10}, {8, 8}, 0};
	frame(NSQ, 1, &one, 1);
	px = window();
	int in = 0, out_green = 0;
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			const int inside = x >= 10 && x < 18 && y >= 10 && y < 18;
			if (inside)
				in += px[y * W + x] == GREEN;
			else
				out_green += px[y * W + x] == GREEN;
		}
	printf("B (green all over, one 8x8 rectangle given): %d of 64 green inside, %d green outside: %s\n", in, out_green,
	       in != 64                        ? "FAIL"
	       : !out_green                    ? "partial copy"
	       : out_green == 8 * W - 64       ? "rows"
	       : out_green == W * H - 64       ? "whole"
	                                       : "FAIL");
	bad |= in == 64 && out_green && out_green != 8 * W - 64 && out_green != W * H - 64;
	bad |= in != 64;

	// C
	frame(NSQ, 0, NULL, 0);
	px = window();
	wrong = 0;
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			wrong += px[y * W + x] != scene(NSQ, x, y);
	printf("C (no rectangles given): %d wrong pixels: %s\n", wrong, wrong ? "FAIL" : "PASS");
	bad |= wrong != 0;

	DeviceWaitIdle(dev);
	DestroySwapchainKHR(dev, sc, NULL);
	xcb_disconnect(c);
	return bad;
}
