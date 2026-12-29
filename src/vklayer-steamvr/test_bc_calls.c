// quest1_vkshim_bc.c against a driver that only notes what reaches it: what a program may do with a BC picture and its memory.
// Usage: test_bc_calls (exit code 0: all as expected).
#include "quest1_vkshim_bc.c"

static int failed;
#define CHECK(what, ok)                                                                                                \
	do {                                                                                                           \
		if (!(ok)) {                                                                                           \
			printf("FAIL: %s\n", what);                                                                    \
			failed = 1;                                                                                    \
		}                                                                                                      \
	} while (0)

// ---- the driver

struct mem {
	char *p;
	int maps;
};
struct buf {
	uint64_t size;
	char *p;
};
static uint64_t handles = 0x1000;
static VkImageCreateInfo made;
static VkImageViewCreateInfo view;
static VkBufferImageCopy up, down;
static VkImageBlit blit;
static VkImageMemoryBarrier seen[4];
static VkBuffer from;
static uint32_t ups, downs, nseen;

static VkResult d_CreateImage(VkDevice d, const VkImageCreateInfo *c, const VkAllocationCallbacks *a, VkImage *o)
{
	made = *c;
	*o = (VkImage)(handles += 16);
	return VK_SUCCESS;
}
static VkResult d_CreateImageView(VkDevice d, const VkImageViewCreateInfo *c, const VkAllocationCallbacks *a, VkImageView *o)
{
	view = *c;
	return VK_SUCCESS;
}
static VkFormat attached;
static VkResult d_CreateRenderPass(VkDevice d, const VkRenderPassCreateInfo *c, const VkAllocationCallbacks *a, VkRenderPass *o)
{
	attached = c->pAttachments[0].format;
	return VK_SUCCESS;
}
static VkResult d_CreateBuffer(VkDevice d, const VkBufferCreateInfo *c, const VkAllocationCallbacks *a, VkBuffer *o)
{
	struct buf *b = calloc(1, sizeof(*b));
	b->size = c->size;
	*o = (VkBuffer)b;
	return VK_SUCCESS;
}
static void d_DestroyBuffer(VkDevice d, VkBuffer b, const VkAllocationCallbacks *a) { free((void *)b); }
static void d_GetBufferMemoryRequirements(VkDevice d, VkBuffer b, VkMemoryRequirements *r)
{
	*r = (VkMemoryRequirements){((struct buf *)b)->size, 64, 1};
}
static VkResult d_AllocateMemory(VkDevice d, const VkMemoryAllocateInfo *c, const VkAllocationCallbacks *a, VkDeviceMemory *o)
{
	struct mem *m = calloc(1, sizeof(*m));
	m->p = calloc(1, c->allocationSize);
	*o = (VkDeviceMemory)m;
	return VK_SUCCESS;
}
static void d_FreeMemory(VkDevice d, VkDeviceMemory m, const VkAllocationCallbacks *a)
{
	free(((struct mem *)m)->p);
	free((void *)m);
}
static VkResult d_MapMemory(VkDevice d, VkDeviceMemory m, VkDeviceSize off, VkDeviceSize n, VkMemoryMapFlags f, void **p)
{
	CHECK("memory is never mapped twice", ++((struct mem *)m)->maps == 1);
	*p = ((struct mem *)m)->p + off;
	return VK_SUCCESS;
}
static void d_UnmapMemory(VkDevice d, VkDeviceMemory m) { ((struct mem *)m)->maps--; }
static VkResult d_BindBufferMemory(VkDevice d, VkBuffer b, VkDeviceMemory m, VkDeviceSize off)
{
	((struct buf *)b)->p = ((struct mem *)m)->p + off;
	return VK_SUCCESS;
}
static void d_CmdCopyBufferToImage(VkCommandBuffer cb, VkBuffer b, VkImage i, VkImageLayout l, uint32_t n, const VkBufferImageCopy *r)
{
	up = *r;
	from = b;
	ups++;
}
static void d_CmdCopyImageToBuffer(VkCommandBuffer cb, VkImage i, VkImageLayout l, VkBuffer b, uint32_t n, const VkBufferImageCopy *r)
{
	down = *r;
	downs++;
}
static void d_CmdBlitImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage t, VkImageLayout tl, uint32_t n, const VkImageBlit *r,
                           VkFilter f)
{
	blit = *r;
}
static void note(uint32_t n, const VkImageMemoryBarrier *im) { memcpy(seen, im, (nseen = n) * sizeof(*im)); }
static void d_CmdPipelineBarrier(VkCommandBuffer cb, VkPipelineStageFlags s, VkPipelineStageFlags t, VkDependencyFlags f, uint32_t nm,
                                 const VkMemoryBarrier *m, uint32_t nb, const VkBufferMemoryBarrier *b, uint32_t ni,
                                 const VkImageMemoryBarrier *im)
{
	note(ni, im);
}
static void d_CmdWaitEvents(VkCommandBuffer cb, uint32_t ne, const VkEvent *e, VkPipelineStageFlags s, VkPipelineStageFlags t, uint32_t nm,
                            const VkMemoryBarrier *m, uint32_t nb, const VkBufferMemoryBarrier *b, uint32_t ni,
                            const VkImageMemoryBarrier *im)
{
	note(ni, im);
}
static VkResult d_AllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo *a, VkCommandBuffer *o)
{
	*o = (VkCommandBuffer)(handles += 16);
	return VK_SUCCESS;
}
static VkResult d_BeginCommandBuffer(VkCommandBuffer c, const VkCommandBufferBeginInfo *b) { return VK_SUCCESS; }
static void d_props(VkPhysicalDevice p, VkPhysicalDeviceMemoryProperties *m)
{
	memset(m, 0, sizeof(*m));
	m->memoryTypeCount = 1;
	m->memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
}
static PFN_vkVoidFunction d_proc(VkDevice d, const char *n)
{
#define X(f)                                                                                                           \
	if (!strcmp(n, "vk" #f))                                                                                       \
		return (PFN_vkVoidFunction)d_##f;
	X(CreateImage) X(CreateImageView) X(CreateRenderPass) X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(AllocateMemory) X(FreeMemory)
	X(MapMemory) X(UnmapMemory) X(BindBufferMemory) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdBlitImage)
	X(CmdPipelineBarrier) X(CmdWaitEvents) X(AllocateCommandBuffers) X(BeginCommandBuffer)
#undef X
	return NULL;
}
static PFN_vkVoidFunction d_instance_proc(VkInstance i, const char *n) { return (PFN_vkVoidFunction)d_props; }

// ---- the program

static VkDevice dev = (VkDevice)0x99;
#define VK(f) ((PFN_vk##f)q1_bc_proc("vk" #f, d_proc(dev, "vk" #f)))

static VkImage image(VkFormat f, uint32_t size, uint32_t mips, VkImageUsageFlags usage)
{
	VkImageCreateInfo c = {.imageType = VK_IMAGE_TYPE_2D, .format = f, .extent = {size, size, 1}, .mipLevels = mips, .arrayLayers = 1,
	                       .samples = VK_SAMPLE_COUNT_1_BIT, .usage = usage};
	VkImage i;
	VK(CreateImage)(dev, &c, NULL, &i);
	return i;
}

static VkBufferImageCopy region(uint32_t size, uint32_t mip)
{
	return (VkBufferImageCopy){.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1}, .imageExtent = {size, size, 1}};
}

int main(void)
{
	setenv("QUEST1_VKSHIM_BC", "1", 1);
	setenv("QUEST1_VKSHIM_BC_MAX", "512", 1);
	q1_bc_device(NULL, dev, d_instance_proc, NULL, d_proc);
	VkCommandBufferAllocateInfo ai = {.commandBufferCount = 1};
	VkCommandBuffer cb;
	VK(AllocateCommandBuffers)(dev, &ai, &cb);
	VkCommandBufferBeginInfo begin = {.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
	VK(BeginCommandBuffer)(cb, &begin);

	// memory: written, unmapped, and only then is the copy recorded
	const uint64_t size = 1 << 20;
	VkBufferCreateInfo bi = {.size = size};
	VkMemoryAllocateInfo mi = {.allocationSize = size};
	VkBuffer b;
	VkDeviceMemory m;
	char *p, *q;
	d_CreateBuffer(dev, &bi, NULL, &b);
	d_AllocateMemory(dev, &mi, NULL, &m);
	VK(BindBufferMemory)(dev, b, m, 0);
	VK(MapMemory)(dev, m, 256, 4096, 0, (void **)&p);
	CHECK("a map starts where the program asks", p == ((struct mem *)m)->p + 256);
	for (int i = 0; i < 4096; i++)
		p[i - 256] = (char)(i * 37 + 11);
	VK(UnmapMemory)(dev, m);
	VkImage t = image(VK_FORMAT_BC1_RGBA_UNORM_BLOCK, 64, 1, 0);
	CHECK("BC1 is made as ETC2", made.format == VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK);
	VkBufferImageCopy r = region(64, 0);
	VK(CmdCopyBufferToImage)(cb, b, t, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
	CHECK("memory unmapped before the copy is recorded: still rewritten", from != b);
	uint8_t block[8];
	for (int i = 0; from != b && i < 16 * 16; i++) {
		q1_bc_block(Q1_BC1, (uint8_t *)((struct mem *)m)->p + i * 8, block);
		CHECK("a block as the codec makes it", !memcmp(block, ((struct buf *)from)->p + up.bufferOffset + i * 8, 8));
	}
	VK(MapMemory)(dev, m, 0, VK_WHOLE_SIZE, 0, (void **)&q);
	CHECK("mapped again: the same place", q == p - 256);

	// a list of the views' formats: left out, BC formats beside our ETC2 picture are the driver's to refuse; MUTABLE_FORMAT instead
	VkFormat fl_fmts[20];
	for (int i = 0; i < 20; i++)
		fl_fmts[i] = VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
	fl_fmts[3] = VK_FORMAT_R8G8B8A8_UNORM;
	VkImageFormatListCreateInfo fl = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO, NULL, 20, fl_fmts};
	VkImageCreateInfo fl_ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .pNext = &fl, .imageType = VK_IMAGE_TYPE_2D,
	                           .format = VK_FORMAT_BC1_RGBA_UNORM_BLOCK, .extent = {64, 64, 1}, .mipLevels = 1, .arrayLayers = 1,
	                           .samples = VK_SAMPLE_COUNT_1_BIT, .usage = VK_IMAGE_USAGE_SAMPLED_BIT};
	VkImage fl_img;
	VK(CreateImage)(dev, &fl_ci, NULL, &fl_img);
	CHECK("20 view formats: the list is left out, with MUTABLE_FORMAT", made.format == VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK && !made.pNext &&
	                                                                      (made.flags & VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT));
	fl.viewFormatCount = 2;
	VK(CreateImage)(dev, &fl_ci, NULL, &fl_img);
	CHECK("a short list too", made.format == VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK && !made.pNext &&
	                              (made.flags & VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT));

	// a picture without its largest mips: 4096 down to 512
	VkImage big = image(VK_FORMAT_BC1_RGBA_UNORM_BLOCK, 4096, 13, 0);
	CHECK("three mips are left out", made.extent.width == 512 && made.mipLevels == 10);
	r = region(512, 3);
	VK(CmdCopyImageToBuffer)(cb, big, VK_IMAGE_LAYOUT_GENERAL, b, 1, &r);
	CHECK("read back: mip 3 is mip 0", downs == 1 && down.imageSubresource.mipLevel == 0);
	r = region(4096, 0);
	VK(CmdCopyImageToBuffer)(cb, big, VK_IMAGE_LAYOUT_GENERAL, b, 1, &r);
	CHECK("read back: nothing for a missing mip", downs == 1);
	VkImageBlit z = {.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1}, .srcOffsets = {{1024, 0, 0}, {2048, 2048, 1}}};
	VK(CmdBlitImage)(cb, big, VK_IMAGE_LAYOUT_GENERAL, t, VK_IMAGE_LAYOUT_GENERAL, 1, &z, VK_FILTER_LINEAR);
	CHECK("a blit from a missing mip: the same place in the largest",
	      blit.srcSubresource.mipLevel == 0 && blit.srcOffsets[0].x == 256 && blit.srcOffsets[1].x == 512 && blit.srcOffsets[1].z == 1);
	z.srcSubresource.mipLevel = 5;
	VK(CmdBlitImage)(cb, big, VK_IMAGE_LAYOUT_GENERAL, t, VK_IMAGE_LAYOUT_GENERAL, 1, &z, VK_FILTER_LINEAR);
	CHECK("a blit from a mip that is there", blit.srcSubresource.mipLevel == 2 && blit.srcOffsets[1].x == 2048);
	VkImageMemoryBarrier im[3] = {{.image = big, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 2, 0, 1}},
	                              {.image = big, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 2, 4, 0, 1}},
	                              {.image = t, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}}};
	for (int i = 0; i < 2; i++) {
		nseen = 0;
		if (i)
			VK(CmdWaitEvents)(cb, 0, NULL, 0, 0, 0, NULL, 0, NULL, 3, im);
		else
			VK(CmdPipelineBarrier)(cb, 0, 0, 0, 0, NULL, 0, NULL, 3, im);
		CHECK("a barrier for missing mips goes, one across them is cut",
		      nseen == 2 && seen[0].subresourceRange.baseMipLevel == 0 && seen[0].subresourceRange.levelCount == 3 && seen[1].image == t);
	}

	// views
	VkImageView v;
	VkImageViewCreateInfo vi = {.image = t, .format = VK_FORMAT_BC1_RGB_UNORM_BLOCK, .components = {.g = VK_COMPONENT_SWIZZLE_A}};
	VK(CreateImageView)(dev, &vi, NULL, &v);
	CHECK("BC1 without alpha is opaque", view.components.a == VK_COMPONENT_SWIZZLE_ONE && view.components.g == VK_COMPONENT_SWIZZLE_ONE &&
	                                         view.components.r == VK_COMPONENT_SWIZZLE_IDENTITY);
	vi.format = VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
	VK(CreateImageView)(dev, &vi, NULL, &v);
	CHECK("BC1 with alpha keeps it", view.components.a == VK_COMPONENT_SWIZZLE_IDENTITY && view.components.g == VK_COMPONENT_SWIZZLE_A);

	// more staging in a command buffer than one row of chunks: none is left empty
	bi.size = mi.allocationSize = 9 << 20;
	VkBuffer wide;
	VkDeviceMemory wm;
	d_CreateBuffer(dev, &bi, NULL, &wide);
	d_AllocateMemory(dev, &mi, NULL, &wm);
	VK(BindBufferMemory)(dev, wide, wm, 0);
	VK(MapMemory)(dev, wm, 0, VK_WHOLE_SIZE, 0, (void **)&q);
	VkImage w = image(VK_FORMAT_BC4_UNORM_BLOCK, 4096, 1, 0);
	ups = 0;
	for (int i = 0; i < 70; i++) {
		r = region(4096, 0);
		VK(CmdCopyBufferToImage)(cb, wide, w, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
	}
	CHECK("70 large copies in a command buffer", ups == 70);

	// 16-bit UNORM: half floats, two bytes stay two bytes
	for (int i = 0; i < 65536; i++) {
		uint16_t h = half((uint16_t)i);
		double v = h >> 10 ? (1 + (h & 1023) / 1024.0) * (1 << (h >> 10)) / 32768.0 : (h & 1023) / 16777216.0;
		if (i && (v / (i / 65535.0) > 1 + 1 / 2047.0 || v / (i / 65535.0) < 1 - 1 / 2047.0)) {
			CHECK("a half float is the nearest one", 0);
			break;
		}
	}
	CHECK("the ends", half(0) == 0 && half(65535) == 0x3C00);
	VkImage heights = image(VK_FORMAT_R16_UNORM, 2048, 12, 0);
	CHECK("R16 is made as half floats, with all its mips",
	      made.format == VK_FORMAT_R16_SFLOAT && made.extent.width == 2048 && made.mipLevels == 12);
	uint16_t *in = (uint16_t *)((struct mem *)m)->p;
	for (int i = 0; i < 300 * 257; i++)
		in[i] = (uint16_t)(i * 251);
	r = region(257, 0);
	r.bufferRowLength = 300;
	VK(CmdCopyBufferToImage)(cb, b, heights, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
	uint16_t *sent = (uint16_t *)(((struct buf *)from)->p + up.bufferOffset);
	int wrong = from == b;
	for (int y = 0; !wrong && y < 257; y++)
		for (int x = 0; x < 257; x++)
			wrong |= sent[y * 257 + x] != half(in[y * 300 + x]);
	CHECK("each row of an odd width", !wrong && up.bufferRowLength == 0);
	VkAttachmentDescription at = {.format = VK_FORMAT_R16_UNORM};
	VkRenderPassCreateInfo pi = {.attachmentCount = 1, .pAttachments = &at};
	VkRenderPass pass;
	VK(CreateRenderPass)(dev, &pi, NULL, &pass);
	CHECK("a pass that draws into it", attached == VK_FORMAT_R16_SFLOAT && at.format == VK_FORMAT_R16_UNORM);

	// BC6H: unpacked, four bytes a texel, or eight with a sign
	VkImage sky = image(VK_FORMAT_BC6H_UFLOAT_BLOCK, 2048, 12, 0);
	CHECK("half of BC_MAX at most", made.format == VK_FORMAT_E5B9G9R9_UFLOAT_PACK32 && made.extent.width == 256 && made.mipLevels == 9);
	uint8_t *blocks = (uint8_t *)((struct mem *)m)->p;
	for (int i = 0; i < 20 * 16 * 16; i++)
		blocks[i] = (uint8_t)(i * 151 + i / 256 * 59);
	for (int sign = 0; sign < 2; sign++) {
		const uint32_t texel = sign ? 8 : 4;
		VkImage one = image(sign ? VK_FORMAT_BC6H_SFLOAT_BLOCK : VK_FORMAT_BC6H_UFLOAT_BLOCK, 62, 1, 0);
		r = region(62, 0); // 16 blocks of a row of 20, the last of them in part
		r.bufferRowLength = 80;
		VK(CmdCopyBufferToImage)(cb, b, one, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
		CHECK("whole blocks are written", from != b && up.bufferRowLength == 64 && up.bufferImageHeight == 64 && up.imageExtent.width == 62);
		uint8_t *got = (uint8_t *)((struct buf *)from)->p + up.bufferOffset;
		wrong = from == b;
		for (int y = 0; !wrong && y < 64; y++)
			for (int x = 0; x < 64; x++) {
				uint16_t px[16][3], v[4] = {0, 0, 0, 0x3C00};
				q1_bc6h(blocks + (y / 4 * 20 + x / 4) * 16, sign, px);
				memcpy(v, px[y % 4 * 4 + x % 4], 6);
				uint32_t e = q1_e5b9g9r9(v);
				wrong |= memcmp(got + (y * 64 + x) * texel, sign ? (void *)v : (void *)&e, texel);
			}
		CHECK("each texel in its place", !wrong);
		int before = downs;
		VK(CmdCopyImageToBuffer)(cb, one, VK_IMAGE_LAYOUT_GENERAL, b, 1, &r);
		CHECK("no read back into a buffer that is too small", downs == before);
	}
	vi = (VkImageViewCreateInfo){.image = sky, .format = VK_FORMAT_BC6H_SFLOAT_BLOCK, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 12, 0, 1}};
	VK(CreateImageView)(dev, &vi, NULL, &v);
	CHECK("a view with the other sign keeps the picture's format", view.format == VK_FORMAT_E5B9G9R9_UFLOAT_PACK32);

	// the picture of the eyes
	const VkImageUsageFlags drawn = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	image(VK_FORMAT_R8G8B8A8_UNORM, 2048, 1, drawn);
	CHECK("a picture that is drawn into and copied: sRGB, for the copy", made.format == VK_FORMAT_R8G8B8A8_SRGB &&
	                                                                          made.flags & VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT);
	image(VK_FORMAT_R8G8B8A8_UNORM, 800, 1, drawn);
	CHECK("an eye of a game at a low resolution too", made.format == VK_FORMAT_R8G8B8A8_SRGB);
	image(VK_FORMAT_R8G8B8A8_UNORM, 256, 1, drawn);
	CHECK("a small one stays", made.format == VK_FORMAT_R8G8B8A8_UNORM);
	image(VK_FORMAT_R8G8B8A8_UNORM, 2048, 1, drawn | VK_IMAGE_USAGE_STORAGE_BIT);
	CHECK("one for storage stays", made.format == VK_FORMAT_R8G8B8A8_UNORM);
	image(VK_FORMAT_R8G8B8A8_UNORM, 2048, 12, drawn);
	CHECK("one with mips stays", made.format == VK_FORMAT_R8G8B8A8_UNORM);

	q1_bc_device_destroyed(dev);
	CHECK("no staging outlives the device", !chunks);
	printf("%s\n", failed ? "FAILED" : "ok");
	return failed;
}
