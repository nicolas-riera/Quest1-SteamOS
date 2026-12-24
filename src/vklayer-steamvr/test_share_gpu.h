// test_share_gpu.h: test_share with the system's Vulkan. The compositor makes an image whose memory it exports as an OPAQUE_FD, the
// application imports it: how SteamVR's client and vrcompositor share every texture (docs/lepton-prep.md, "What crosses over").
// The application clears it to the round's number on the GPU, the compositor copies it out and looks.
// A driver that does not share memory so (a virtual machine's) is tested without the picture: the semaphores alone.
#define G_W 256
#define G_H 128

static VkDevice g_dev;
static uint32_t g_family;
static bool g_app, g_picture;
static VkImage g_image;
static VkDeviceMemory g_image_mem, g_buffer_mem;
static VkBuffer g_buffer;
static const uint8_t *g_pixels;
static VkCommandPool g_pool;
static VkCommandBuffer g_cmd;
#define G(f) ((PFN_vk##f)gdpa(g_dev, "vk" #f))

static PFN_vkGetInstanceProcAddr g_loader(void)
{
#ifdef __ANDROID__
	void *lib = dlopen("libvulkan.so", RTLD_NOW);
#else
	void *lib = dlopen("libvulkan.so.1", RTLD_NOW);
#endif
	if (!lib)
		FAIL("%s", dlerror());
	return (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
}

static VkPhysicalDevice g_pick(VkInstance inst)
{
	VkPhysicalDevice pd;
	uint32_t n = 1;
	VkResult r = ((PFN_vkEnumeratePhysicalDevices)gipa(inst, "vkEnumeratePhysicalDevices"))(inst, &n, &pd);
	CHECK((r == VK_SUCCESS || r == VK_INCOMPLETE) && n == 1);
	VkPhysicalDeviceProperties p;
	((PFN_vkGetPhysicalDeviceProperties)gipa(inst, "vkGetPhysicalDeviceProperties"))(pd, &p);
	SAY("%s: %s, Vulkan %u.%u.%u", who, p.deviceName, VK_API_VERSION_MAJOR(p.apiVersion), VK_API_VERSION_MINOR(p.apiVersion),
	    VK_API_VERSION_PATCH(p.apiVersion));
	VkQueueFamilyProperties q[8];
	n = 8;
	((PFN_vkGetPhysicalDeviceQueueFamilyProperties)gipa(inst, "vkGetPhysicalDeviceQueueFamilyProperties"))(pd, &n, q);
	for (uint32_t i = 0; i < n; i++)
		if (q[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
			g_family = i;
			return pd;
		}
	FAIL("no graphics queue");
}

static void g_give(const void *p, size_t n) { CHECK(write(sock, p, n) == (ssize_t)n); }
static void g_take(void *p, size_t n) { CHECK(recv(sock, p, n, MSG_WAITALL) == (ssize_t)n); }
static void give_fd(int fd);
static int take_fd(void);

static uint32_t g_type(const VkPhysicalDeviceMemoryProperties *mp, uint32_t bits, VkMemoryPropertyFlags want)
{
	for (uint32_t i = 0; i < mp->memoryTypeCount; i++)
		if ((bits & (1u << i)) && (mp->memoryTypes[i].propertyFlags & want) == want)
			return i;
	FAIL("no memory type for 0x%x", want);
}

//! Both sides can share an image, or neither tries
static void g_agree(bool mine)
{
	uint8_t a = mine, b;
	g_give(&a, 1);
	g_take(&b, 1);
	g_picture = a && b;
}

static VkQueue g_open(VkInstance inst, VkPhysicalDevice pd, VkDevice dev, bool app)
{
	VkQueue queue;
	g_dev = dev;
	g_app = app;
	G(GetDeviceQueue)(dev, g_family, 0, &queue);
	VkCommandPoolCreateInfo pc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, g_family};
	OK(G(CreateCommandPool)(dev, &pc, NULL, &g_pool));
	VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, g_pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
	OK(G(AllocateCommandBuffers)(dev, &ca, &g_cmd));

	const VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
	                                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	VkPhysicalDeviceExternalImageFormatInfo xf = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO, NULL,
	                                              VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
	VkPhysicalDeviceImageFormatInfo2 fi = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &xf, VK_FORMAT_R8G8B8A8_UNORM,
	                                       VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, 0};
	VkExternalImageFormatProperties xp = {VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
	VkImageFormatProperties2 fp = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, &xp};
	const VkExternalMemoryFeatureFlags both = VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT | VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
	g_agree(((PFN_vkGetPhysicalDeviceImageFormatProperties2)gipa(inst, "vkGetPhysicalDeviceImageFormatProperties2"))(pd, &fi, &fp) ==
	            VK_SUCCESS &&
	        (xp.externalMemoryProperties.externalMemoryFeatures & both) == both && G(GetMemoryFdKHR));
	if (!g_picture)
		return queue;

	VkPhysicalDeviceMemoryProperties mp;
	((PFN_vkGetPhysicalDeviceMemoryProperties)gipa(inst, "vkGetPhysicalDeviceMemoryProperties"))(pd, &mp);
	VkExternalMemoryImageCreateInfo xi = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, NULL, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
	VkImageCreateInfo ic = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &xi};
	ic.imageType = VK_IMAGE_TYPE_2D;
	ic.format = VK_FORMAT_R8G8B8A8_UNORM;
	ic.extent = (VkExtent3D){G_W, G_H, 1};
	ic.mipLevels = ic.arrayLayers = 1;
	ic.samples = VK_SAMPLE_COUNT_1_BIT;
	ic.usage = usage;
	OK(G(CreateImage)(dev, &ic, NULL, &g_image));
	VkMemoryRequirements mr;
	G(GetImageMemoryRequirements)(dev, g_image, &mr);
	uint32_t type = g_type(&mp, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	uint64_t about[2] = {mr.size, type};
	VkMemoryDedicatedAllocateInfo ded = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, NULL, g_image, VK_NULL_HANDLE};
	if (!app) {
		VkExportMemoryAllocateInfo ex = {VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &ded, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
		VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &ex, mr.size, type};
		OK(G(AllocateMemory)(dev, &ma, NULL, &g_image_mem));
		VkMemoryGetFdInfoKHR gf = {VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, NULL, g_image_mem, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
		int fd;
		OK(G(GetMemoryFdKHR)(dev, &gf, &fd));
		g_give(about, sizeof(about));
		give_fd(fd);
	} else {
		g_take(about, sizeof(about));
		int fd = take_fd();
		// Another size is another layout (compressed or not) for the same image: noise in SteamVR (quest1_compat_memory.c)
		if (about[0] != mr.size)
			FAIL("the same image takes %llu bytes here and %llu there: the drivers differ", (unsigned long long)mr.size, (unsigned long long)about[0]);
		VkImportMemoryFdInfoKHR im = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, &ded, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, fd};
		VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &im, about[0], (uint32_t)about[1]};
		OK(G(AllocateMemory)(dev, &ma, NULL, &g_image_mem));
	}
	OK(G(BindImageMemory)(dev, g_image, g_image_mem, 0));

	VkBufferCreateInfo bc = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, G_W * G_H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT};
	OK(G(CreateBuffer)(dev, &bc, NULL, &g_buffer));
	G(GetBufferMemoryRequirements)(dev, g_buffer, &mr);
	VkMemoryAllocateInfo ma = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, mr.size,
	                           g_type(&mp, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
	OK(G(AllocateMemory)(dev, &ma, NULL, &g_buffer_mem));
	OK(G(BindBufferMemory)(dev, g_buffer, g_buffer_mem, 0));
	OK(G(MapMemory)(dev, g_buffer_mem, 0, VK_WHOLE_SIZE, 0, (void **)&g_pixels));
	return queue;
}

static VkCommandBuffer g_record(uint32_t i)
{
	VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
	OK(G(BeginCommandBuffer)(g_cmd, &bi));
	if (g_picture) {
		VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0,
		                          g_app ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_TRANSFER_READ_BIT,
		                          g_app && i == 1 ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
		                          VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, g_image, all};
		G(CmdPipelineBarrier)(g_cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
		if (g_app) {
			VkClearColorValue c = {{(i & 255) / 255.f, (i >> 8) / 255.f, 90 / 255.f, 1}};
			G(CmdClearColorImage)(g_cmd, g_image, VK_IMAGE_LAYOUT_GENERAL, &c, 1, &all);
			b.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
			b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
			G(CmdPipelineBarrier)(g_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
		} else {
			VkBufferImageCopy r = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {G_W, G_H, 1}};
			G(CmdCopyImageToBuffer)(g_cmd, g_image, VK_IMAGE_LAYOUT_GENERAL, g_buffer, 1, &r);
			VkBufferMemoryBarrier h = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT,
			                           VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, g_buffer, 0, VK_WHOLE_SIZE};
			G(CmdPipelineBarrier)(g_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &h, 0, NULL);
		}
	}
	OK(G(EndCommandBuffer)(g_cmd));
	return g_cmd;
}

static void g_check(uint32_t i)
{
	if (g_app || !g_picture)
		return;
	const size_t at[] = {0, (G_H / 2) * G_W + G_W / 2, G_W * G_H - 1};
	for (int k = 0; k < 3; k++) {
		const uint8_t *p = g_pixels + 4 * at[k];
		if (p[0] != (i & 255) || p[1] != (i >> 8) || p[2] != 90 || p[3] != 255)
			FAIL("round %u: pixel %zu is %u %u %u %u", i, at[k], p[0], p[1], p[2], p[3]);
	}
}

static const char *g_said(void) { return g_picture ? " with an image" : " (without a shared image)"; }

static void g_close(void)
{
	if (g_picture) {
		G(DestroyBuffer)(g_dev, g_buffer, NULL);
		G(FreeMemory)(g_dev, g_buffer_mem, NULL);
		G(DestroyImage)(g_dev, g_image, NULL);
		G(FreeMemory)(g_dev, g_image_mem, NULL);
	}
	G(DestroyCommandPool)(g_dev, g_pool, NULL);
}
