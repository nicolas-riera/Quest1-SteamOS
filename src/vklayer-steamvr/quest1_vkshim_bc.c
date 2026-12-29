// quest1_vkshim_bc: BC textures for programs that need them (QUEST1_VKSHIM_BC=1: the games Steam starts), on a GPU that has none.
//
// The program is told that BC1 to BC7 are there. Its images are made as ETC2 or EAC (quest1_bc.h), whose blocks have the same
// size, and what it copies into them from a buffer is rewritten on the CPU as the copy is recorded, into a buffer of ours.
//
// BC6H (HDR: skies, reflections, baked light) has no such twin: its texels are unpacked to E5B9G9R9, or to RGBA16F when they are
// signed. That is 4 or 8 bytes a texel for its one, so half of BC_MAX is the limit for them.
//
// QUEST1_VKSHIM_BC_MAX=1024: an image of these formats that is larger is made without its largest mips, down to that size.
// The headset's eyes are about 1400 pixels wide, and a PC game brings 4096x4096 textures of 21 MB each: Aperture Hand Lab
// makes 11 of them before its first scene shows (2026-12-26). The program sees all its mips; what it does to a missing one
// is dropped, and a view of it shows the largest there is.
//
// The same is done for the 16-bit UNORM formats, which this GPU has for vertices only: their pictures are made with half floats, of the
// same size, and what is copied into them is rewritten. A game with Unity's terrain keeps its heights in R16_UNORM (Sopwith VR ended
// at its first level without it, 2026-12-26). A half float has 11 bits: a height is off by 1/4096 of itself at most.
//
// What it relies on: the source buffer is in host-visible memory and holds its texels when the copy is recorded. That is
// how DXVK uploads. A copy from memory the CPU cannot see is left alone, and said once.
#pragma GCC optimize("O3") // a third off the time of a block
#include "quest1_vkshim_bc.h"
#include "quest1_bc.h"
#include "quest1_bc6h.h"

#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct {
	VkFormat bc, ours;
	enum q1_bc codec;
	uint32_t half; // no blocks: the bytes of a texel, 16-bit UNORM values to be made half floats
	uint32_t wide; // BC6H: the bytes of a texel of ours, which has no blocks
} table[] = {
    {VK_FORMAT_BC1_RGB_UNORM_BLOCK, VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK, Q1_BC1, 0, 0},
    {VK_FORMAT_BC1_RGB_SRGB_BLOCK, VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK, Q1_BC1, 0, 0},
    {VK_FORMAT_BC1_RGBA_UNORM_BLOCK, VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK, Q1_BC1, 0, 0},
    {VK_FORMAT_BC1_RGBA_SRGB_BLOCK, VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK, Q1_BC1, 0, 0},
    {VK_FORMAT_BC2_UNORM_BLOCK, VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK, Q1_BC2, 0, 0},
    {VK_FORMAT_BC2_SRGB_BLOCK, VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK, Q1_BC2, 0, 0},
    {VK_FORMAT_BC3_UNORM_BLOCK, VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK, Q1_BC3, 0, 0},
    {VK_FORMAT_BC3_SRGB_BLOCK, VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK, Q1_BC3, 0, 0},
    {VK_FORMAT_BC4_UNORM_BLOCK, VK_FORMAT_EAC_R11_UNORM_BLOCK, Q1_BC4, 0, 0},
    {VK_FORMAT_BC4_SNORM_BLOCK, VK_FORMAT_EAC_R11_SNORM_BLOCK, Q1_BC4S, 0, 0},
    {VK_FORMAT_BC5_UNORM_BLOCK, VK_FORMAT_EAC_R11G11_UNORM_BLOCK, Q1_BC5, 0, 0},
    {VK_FORMAT_BC5_SNORM_BLOCK, VK_FORMAT_EAC_R11G11_SNORM_BLOCK, Q1_BC5S, 0, 0},
    {VK_FORMAT_BC7_UNORM_BLOCK, VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK, Q1_BC7, 0, 0},
    {VK_FORMAT_BC7_SRGB_BLOCK, VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK, Q1_BC7, 0, 0},
    {VK_FORMAT_R16_UNORM, VK_FORMAT_R16_SFLOAT, 0, 2, 0},
    {VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16_SFLOAT, 0, 4, 0},
    {VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT, 0, 8, 0},
    {VK_FORMAT_BC6H_UFLOAT_BLOCK, VK_FORMAT_E5B9G9R9_UFLOAT_PACK32, 0, 0, 4},
    {VK_FORMAT_BC6H_SFLOAT_BLOCK, VK_FORMAT_R16G16B16A16_SFLOAT, 0, 0, 8},
};

static int find(VkFormat f)
{
	for (unsigned i = 0; i < sizeof(table) / sizeof(table[0]); i++)
		if (table[i].bc == f)
			return (int)i;
	return -1;
}

static VkFormat ours(VkFormat f)
{
	int i = find(f);
	return i < 0 ? f : table[i].ours;
}

bool q1_bc_on(void)
{
	static int on = -1;
	if (on < 0) {
		const char *e = getenv("QUEST1_VKSHIM_BC");
		on = e && *e == '1';
	}
	return on;
}

static uint32_t largest(void)
{
	static int max = -1;
	if (max < 0) {
		const char *e = getenv("QUEST1_VKSHIM_BC_MAX");
		int v = e ? atoi(e) : 0;
		max = v >= 256 ? v : 0; // under that a size is a slip
	}
	return (uint32_t)max;
}

// ---- what is known of the program's objects

struct obj {
	struct obj *next;
	uint64_t key;
	uint64_t mem, off;      // a buffer's
	char *map;              // a memory's, at its offset 0
	uint64_t pool;          // a command buffer's
	uint64_t fence;         // the one that tells it is done, when it is submitted once only
	bool once;
	struct chunk **used;    // and the staging it holds until it is recorded again
	unsigned uses, room;
	int fmt;       // an image's
	uint32_t skip; // and how many of its largest mips were not made
};
struct map {
	struct obj *slot[1024];
};
static struct map images, buffers, memories, cmds;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; //!< the maps and the staging

static unsigned hash(uint64_t k) { return (unsigned)((k * 0x9E3779B97F4A7C15ull) >> 54); }

static struct obj *get(struct map *m, uint64_t k)
{
	struct obj *o = m->slot[hash(k)];
	while (o && o->key != k)
		o = o->next;
	return o;
}

static struct obj *put(struct map *m, uint64_t k)
{
	struct obj *o = get(m, k);
	if (!o && (o = calloc(1, sizeof(*o)))) {
		o->key = k;
		o->next = m->slot[hash(k)];
		m->slot[hash(k)] = o;
	}
	return o;
}

static void drop(struct map *m, uint64_t k)
{
	for (struct obj **p = &m->slot[hash(k)]; *p; p = &(*p)->next)
		if ((*p)->key == k) {
			struct obj *o = *p;
			*p = o->next;
			free(o->used);
			free(o);
			return;
		}
}

// ---- the functions below ours

#define FNS(X)                                                                                                         \
	X(CreateImage) X(DestroyImage) X(CreateImageView) X(BindBufferMemory) X(BindBufferMemory2) X(DestroyBuffer)     \
	X(AllocateMemory) X(MapMemory) X(UnmapMemory) X(FreeMemory) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer)     \
	X(AllocateCommandBuffers) X(FreeCommandBuffers) X(BeginCommandBuffer) X(ResetCommandBuffer) X(ResetCommandPool)  \
	X(DestroyCommandPool) X(CmdPipelineBarrier) X(CmdWaitEvents) X(CmdCopyImage) X(CmdBlitImage) X(CreateRenderPass) \
	X(QueueSubmit) X(WaitForFences) X(GetFenceStatus) X(GetPhysicalDeviceFeatures) X(GetPhysicalDeviceFeatures2)     \
	X(GetPhysicalDeviceFormatProperties) X(GetPhysicalDeviceFormatProperties2)                                      \
	X(GetPhysicalDeviceImageFormatProperties) X(GetPhysicalDeviceImageFormatProperties2)
#define X(n) static PFN_vk##n real_##n;
FNS(X)
#undef X
static PFN_vkCreateBuffer real_CreateBuffer;
static PFN_vkGetBufferMemoryRequirements real_GetBufferMemoryRequirements;
static VkPhysicalDeviceMemoryProperties props;

// ---- staging: chunks written once, used again when the command buffers that read them are recorded again

#define CHUNK (8u << 20)
struct chunk {
	struct chunk *next;
	VkDevice dev;
	VkBuffer buf;
	VkDeviceMemory mem;
	char *map;
	uint64_t size, used;
	unsigned refs;
};
static struct chunk *chunks;
static atomic_uint holders; //!< command buffers with staging

static struct chunk *chunk_new(VkDevice d, uint64_t size)
{
	struct chunk *c = calloc(1, sizeof(*c));
	if (!c)
		return NULL;
	c->dev = d;
	c->size = size > CHUNK ? size : CHUNK;
	VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	bi.size = c->size;
	bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	VkMemoryRequirements r;
	if (real_CreateBuffer(d, &bi, NULL, &c->buf) != VK_SUCCESS)
		goto fail;
	real_GetBufferMemoryRequirements(d, c->buf, &r);
	const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	for (uint32_t i = 0; i < props.memoryTypeCount; i++) {
		if (!(r.memoryTypeBits >> i & 1) || (props.memoryTypes[i].propertyFlags & want) != want)
			continue;
		VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, r.size, i};
		if (real_AllocateMemory(d, &ai, NULL, &c->mem) != VK_SUCCESS)
			continue;
		if (real_BindBufferMemory(d, c->buf, c->mem, 0) == VK_SUCCESS &&
		    real_MapMemory(d, c->mem, 0, VK_WHOLE_SIZE, 0, (void **)&c->map) == VK_SUCCESS) {
			c->next = chunks;
			chunks = c;
			return c;
		}
		real_FreeMemory(d, c->mem, NULL);
		break;
	}
	real_DestroyBuffer(d, c->buf, NULL);
fail:
	free(c);
	return NULL;
}

static void chunk_free(struct chunk *c)
{
	for (struct chunk **p = &chunks; *p; p = &(*p)->next)
		if (*p == c) {
			*p = c->next;
			break;
		}
	real_DestroyBuffer(c->dev, c->buf, NULL);
	real_FreeMemory(c->dev, c->mem, NULL);
	free(c);
}

//! Room for `size` bytes that lives as long as what `cb` holds now. Lock held.
static struct chunk *staging(VkDevice d, struct obj *cb, uint64_t size, uint64_t *off)
{
	struct chunk *c = chunks;
	while (c && (c->dev != d || c->size - c->used < size))
		c = c->next;
	unsigned i = 0;
	if (c)
		while (i < cb->uses && cb->used[i] != c)
			i++;
	else
		i = cb->uses;
	if (i == cb->room) {
		struct chunk **more = realloc(cb->used, (i + 16) * sizeof(*more));
		if (!more)
			return NULL;
		cb->used = more;
		cb->room = i + 16;
	}
	if (!c && !(c = chunk_new(d, size)))
		return NULL;
	if (i == cb->uses) {
		holders += !cb->uses;
		cb->used[cb->uses++] = c;
		c->refs++;
	}
	*off = c->used;
	c->used += (size + 255) & ~255ull;
	c->used = c->used > c->size ? c->size : c->used;
	return c;
}

//! What a command buffer held is free again: it is recorded anew or its fence has signalled, so the GPU is done with it.
//! Lock held.
static void release(struct obj *cb)
{
	holders -= !!cb->uses;
	for (unsigned i = 0; i < cb->uses; i++) {
		struct chunk *c = cb->used[i];
		if (--c->refs)
			continue;
		c->used = 0;
		unsigned idle = 0; // one kept for the next texture, the rest given back
		for (struct chunk *o = chunks; o; o = o->next)
			idle += !o->refs;
		if (idle > 1 || c->size > CHUNK)
			chunk_free(c);
	}
	cb->uses = 0;
}

// ---- the work, shared by a few threads

//! A 16-bit UNORM value as the nearest half float.
static uint16_t half(uint16_t v)
{
	union {
		float f;
		uint32_t u;
	} x = {v / 65535.0f};
	int e = (int)(x.u >> 23) - 127;
	if (e < -14) // below the smallest normal one
		return (uint16_t)(x.f * 16777216.0f + 0.5f);
	return (uint16_t)(((uint32_t)(e + 15) << 10) + (((x.u & 0x7FFFFF) + 0x1000) >> 13));
}

struct job {
	bool half;
	uint32_t wide;                  // BC6H: the bytes of a texel written
	enum q1_bc codec;
	const char *src;
	char *dst;
	uint32_t w, rows, bytes;        // blocks in a row, rows, bytes of a block
	uint64_t src_row;               // bytes from a row to the next
	atomic_uint row, done;
};
static struct job *current;
static pthread_mutex_t work_lock = PTHREAD_MUTEX_INITIALIZER, one_job = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t work_cond = PTHREAD_COND_INITIALIZER, idle_cond = PTHREAD_COND_INITIALIZER;
static unsigned long job_no;
static int busy;

//! A row of BC6H blocks as four rows of texels.
static void unpack(const struct job *j, const uint8_t *s, uint8_t *d)
{
	const uint32_t texel = j->wide, pitch = j->w * 4 * texel;
	for (uint32_t x = 0; x < j->w; x += 32) {
		uint32_t n = j->w - x < 32 ? j->w - x : 32;
		uint8_t run[32 * 16], out[4][32 * 4 * 8];
		memcpy(run, s + (uint64_t)x * 16, n * 16);
		for (uint32_t i = 0; i < n; i++) {
			uint16_t px[16][3];
			q1_bc6h(run + i * 16, texel == 8, px);
			for (uint32_t t = 0; t < 16; t++) {
				uint8_t *to = out[t / 4] + (i * 4 + t % 4) * texel;
				if (texel == 8) {
					uint16_t v[4] = {px[t][0], px[t][1], px[t][2], 0x3C00};
					memcpy(to, v, 8);
				} else {
					uint32_t v = q1_e5b9g9r9(px[t]);
					memcpy(to, &v, 4);
				}
			}
		}
		for (uint32_t k = 0; k < 4; k++)
			memcpy(d + (uint64_t)k * pitch + (uint64_t)x * 4 * texel, out[k], n * 4 * texel);
	}
}

static void work(struct job *j)
{
	uint32_t y;
	while ((y = atomic_fetch_add(&j->row, 1)) < j->rows) {
		const uint8_t *s = (const uint8_t *)j->src + y * j->src_row;
		if (j->wide) {
			unpack(j, s, (uint8_t *)j->dst + (uint64_t)y * j->w * 16 * j->wide);
			continue;
		}
		uint8_t *d = (uint8_t *)j->dst + (uint64_t)y * j->w * j->bytes;
		// The blob's "cached" coherent memory is write-combined: read by single blocks it is many times slower than in runs
		for (uint32_t x = 0; x < j->w; x += 64) {
			uint32_t n = j->w - x < 64 ? j->w - x : 64;
			uint8_t run[64 * 16];
			memcpy(run, s + (uint64_t)x * j->bytes, n * j->bytes);
			for (uint32_t i = 0; j->half && i < n * j->bytes / 2; i++) {
				uint16_t v;
				memcpy(&v, run + i * 2, 2);
				v = half(v);
				memcpy(run + i * 2, &v, 2);
			}
			for (uint32_t i = 0; !j->half && i < n; i++)
				q1_bc_block(j->codec, run + i * j->bytes, run + i * j->bytes);
			memcpy(d + (uint64_t)x * j->bytes, run, n * j->bytes);
		}
	}
}

static void *worker(void *arg)
{
	(void)arg;
	unsigned long seen = 0;
	pthread_mutex_lock(&work_lock);
	for (;;) {
		while (!current || job_no == seen)
			pthread_cond_wait(&work_cond, &work_lock);
		struct job *j = current;
		seen = job_no;
		busy++;
		pthread_mutex_unlock(&work_lock);
		work(j);
		pthread_mutex_lock(&work_lock);
		if (!--busy)
			pthread_cond_signal(&idle_cond);
	}
	return NULL;
}

static void start_workers(void)
{
	sigset_t all, old; // the program's signals are not for these threads (Wine drives its own by them)
	sigfillset(&all);
	pthread_sigmask(SIG_SETMASK, &all, &old);
	for (int i = 0; i < 3; i++) {
		pthread_t t;
		if (pthread_create(&t, NULL, worker, NULL) == 0)
			pthread_detach(t);
	}
	pthread_sigmask(SIG_SETMASK, &old, NULL);
}

static void convert(struct job *j)
{
	if ((uint64_t)j->w * j->rows < 512) { // smaller than waking the others is worth
		work(j);
		return;
	}
	static pthread_once_t once = PTHREAD_ONCE_INIT;
	pthread_once(&once, start_workers);
	pthread_mutex_lock(&one_job);
	pthread_mutex_lock(&work_lock);
	current = j;
	job_no++;
	pthread_cond_broadcast(&work_cond);
	pthread_mutex_unlock(&work_lock);
	work(j);
	pthread_mutex_lock(&work_lock);
	current = NULL;
	while (busy)
		pthread_cond_wait(&idle_cond, &work_lock);
	pthread_mutex_unlock(&work_lock);
	pthread_mutex_unlock(&one_job);
}

// ---- the calls

static void say_once(atomic_int *said, const char *what)
{
	if (!atomic_exchange(said, 1))
		fprintf(stderr, "quest1_vkshim: BC textures: %s\n", what);
}

/*!
 * Whether an RGBA8 picture is made as an sRGB one. vrclient copies each eye that a game hands in to a shared picture of its own, which
 * is R8G8B8A8_SRGB. For a copy between UNORM and sRGB this driver makes a buffer of 16 bytes a texel of the source in the command
 * buffer, cleared and given back each time (docs/hand-tracking.md, 2026-12-02): 76 MB for Aperture Hand Lab's picture of both
 * eyes, 2992x1664 (2026-12-26). Between two sRGB pictures it is a plain copy. The bits are the same ones: a program draws into it
 * and reads it through views, and those keep the format that it asks for. Not for what goes by the image's own format: storage,
 * several mips (made with blits), memory shared with others. A multisampled picture resolved into this one goes by it too, and has not
 * been tried: q1-proton switches multisampling off. Two calls go by the image's own format as well: vkCmdClearColorImage, which takes
 * the colour as linear and encodes it into this sRGB picture, and vkCmdBlitImage from it into a UNORM picture, which decodes on the
 * way (bc_CmdBlitImage passes that one on as it is). DXVK-Sarek makes neither with a picture like this: it clears a render target
 * with the attachments of a render pass (vkCmdClearAttachments), and blits only pictures of one format or through a shader.
 */
static bool eyes(const VkImageCreateInfo *c)
{
	const VkBaseInStructure *p = c->pNext;
	if (p) { // a list of the views' formats and nothing else, sRGB among them
		const VkImageFormatListCreateInfo *l = c->pNext;
		uint32_t i = 0;
		if (p->sType != VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO || p->pNext)
			return false;
		while (i < l->viewFormatCount && l->pViewFormats[i] != VK_FORMAT_R8G8B8A8_SRGB)
			i++;
		if (l->viewFormatCount && i == l->viewFormatCount)
			return false;
	}
	const VkImageUsageFlags drawn = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	return c->format == VK_FORMAT_R8G8B8A8_UNORM && c->imageType == VK_IMAGE_TYPE_2D && c->tiling == VK_IMAGE_TILING_OPTIMAL &&
	       c->mipLevels == 1 && c->samples == VK_SAMPLE_COUNT_1_BIT && (c->usage & drawn) == drawn &&
	       !(c->usage & VK_IMAGE_USAGE_STORAGE_BIT) && !(c->flags & ~VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT) &&
	       (uint64_t)c->extent.width * c->extent.height >= 512 * 512; // (an eye at 800x890 is one: 11 MB and 15 ms a picture)
}

static VKAPI_ATTR VkResult VKAPI_CALL bc_CreateImage(VkDevice d, const VkImageCreateInfo *ci, const VkAllocationCallbacks *a, VkImage *out)
{
	int f = find(ci->format);
	if (f < 0) {
		VkImageCreateInfo e = *ci;
		if (eyes(ci)) {
			e.format = VK_FORMAT_R8G8B8A8_SRGB;
			e.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
		}
		return real_CreateImage(d, &e, a, out);
	}
	VkImageCreateInfo c = *ci;
	c.format = table[f].ours;
	const VkBaseInStructure *p = c.pNext; // a list right behind it: the formats of the views
	if (p && p->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO) {
		// left out, whatever its length: it names the program's BC formats beside our ETC2 picture, and a driver takes at most 16.
		// With MUTABLE_FORMAT a view may be made in any format compatible with the image's; bc_CreateImageView asks for ours.
		c.pNext = p->pNext;
		c.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
	}
	const VkImageCreateFlags plain = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT | VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
	const uint32_t max = table[f].wide ? largest() / 2 : largest();
	uint32_t skip = 0;
	while (max && !table[f].half && c.imageType == VK_IMAGE_TYPE_2D && !(c.flags & ~plain) && c.mipLevels > 1 &&
	       (c.extent.width > max || c.extent.height > max)) {
		c.extent.width = c.extent.width > 1 ? c.extent.width / 2 : 1;
		c.extent.height = c.extent.height > 1 ? c.extent.height / 2 : 1;
		c.mipLevels--;
		skip++;
	}
	VkResult r = real_CreateImage(d, &c, a, out);
	if (r == VK_SUCCESS) {
		pthread_mutex_lock(&lock);
		struct obj *o = put(&images, (uint64_t)*out);
		if (o) {
			o->fmt = f;
			o->skip = skip;
		}
		pthread_mutex_unlock(&lock);
	}
	return r;
}

static uint32_t skipped(VkImage i)
{
	if (!largest())
		return 0;
	pthread_mutex_lock(&lock);
	struct obj *o = get(&images, (uint64_t)i);
	uint32_t n = o ? o->skip : 0;
	pthread_mutex_unlock(&lock);
	return n;
}

//! A range of the program's mips as ours; false when it has only missing ones.
static bool range(VkImageSubresourceRange *r, uint32_t skip)
{
	uint32_t from = r->baseMipLevel, end = from + r->levelCount;
	r->baseMipLevel = from > skip ? from - skip : 0;
	if (r->levelCount == VK_REMAINING_MIP_LEVELS)
		return true;
	if (end <= skip)
		return false;
	r->levelCount = end - skip - r->baseMipLevel;
	return true;
}

static VKAPI_ATTR void VKAPI_CALL bc_DestroyImage(VkDevice d, VkImage i, const VkAllocationCallbacks *a)
{
	pthread_mutex_lock(&lock);
	drop(&images, (uint64_t)i);
	pthread_mutex_unlock(&lock);
	real_DestroyImage(d, i, a);
}

static VKAPI_ATTR VkResult VKAPI_CALL bc_CreateImageView(VkDevice d, const VkImageViewCreateInfo *ci, const VkAllocationCallbacks *a,
                                                         VkImageView *out)
{
	VkImageViewCreateInfo c = *ci;
	c.format = ours(c.format);
	if (ci->format == VK_FORMAT_BC1_RGB_UNORM_BLOCK || ci->format == VK_FORMAT_BC1_RGB_SRGB_BLOCK) { // opaque; ours has alpha
		VkComponentSwizzle *to = &c.components.r;
		for (int i = 0; i < 4; i++)
			if (to[i] == VK_COMPONENT_SWIZZLE_A || (i == 3 && to[i] == VK_COMPONENT_SWIZZLE_IDENTITY))
				to[i] = VK_COMPONENT_SWIZZLE_ONE;
	}
	if (ci->format == VK_FORMAT_BC4_SNORM_BLOCK || ci->format == VK_FORMAT_BC5_SNORM_BLOCK) {
		static atomic_int said;
		pthread_mutex_lock(&lock);
		struct obj *o = get(&images, (uint64_t)c.image);
		bool other = o && table[o->fmt].bc != ci->format;
		pthread_mutex_unlock(&lock);
		if (other)
			say_once(&said, "a signed view of an unsigned BC4 or BC5 picture: its values are off");
	}
	int f = find(ci->format);
	if (f >= 0 && table[f].wide) { // signed and unsigned are of two sizes here
		static atomic_int said;
		pthread_mutex_lock(&lock);
		struct obj *o = get(&images, (uint64_t)c.image);
		bool other = o && table[o->fmt].wide && o->fmt != f;
		if (other)
			c.format = table[o->fmt].ours;
		pthread_mutex_unlock(&lock);
		if (other)
			say_once(&said, "a BC6H picture seen with the other sign: its own is kept");
	}
	uint32_t skip = skipped(c.image);
	if (skip && !range(&c.subresourceRange, skip))
		c.subresourceRange.levelCount = 1; // the largest there is stands in
	return real_CreateImageView(d, &c, a, out);
}

static VKAPI_ATTR VkResult VKAPI_CALL bc_CreateRenderPass(VkDevice d, const VkRenderPassCreateInfo *ci, const VkAllocationCallbacks *a,
                                                          VkRenderPass *out)
{
	VkAttachmentDescription at[16];
	VkRenderPassCreateInfo c = *ci;
	for (uint32_t i = 0; c.attachmentCount <= 16 && i < c.attachmentCount; i++) {
		at[i] = ci->pAttachments[i];
		at[i].format = ours(at[i].format);
	}
	if (c.attachmentCount <= 16)
		c.pAttachments = at;
	return real_CreateRenderPass(d, &c, a, out);
}

static void bound(VkBuffer b, VkDeviceMemory m, VkDeviceSize off)
{
	pthread_mutex_lock(&lock);
	struct obj *o = put(&buffers, (uint64_t)b);
	if (o) {
		o->mem = (uint64_t)m;
		o->off = off;
	}
	pthread_mutex_unlock(&lock);
}

static VKAPI_ATTR VkResult VKAPI_CALL bc_BindBufferMemory(VkDevice d, VkBuffer b, VkDeviceMemory m, VkDeviceSize off)
{
	VkResult r = real_BindBufferMemory(d, b, m, off);
	if (r == VK_SUCCESS)
		bound(b, m, off);
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL bc_BindBufferMemory2(VkDevice d, uint32_t n, const VkBindBufferMemoryInfo *bi)
{
	VkResult r = real_BindBufferMemory2(d, n, bi);
	for (uint32_t i = 0; r == VK_SUCCESS && i < n; i++)
		bound(bi[i].buffer, bi[i].memory, bi[i].memoryOffset);
	return r;
}

static VKAPI_ATTR void VKAPI_CALL bc_DestroyBuffer(VkDevice d, VkBuffer b, const VkAllocationCallbacks *a)
{
	pthread_mutex_lock(&lock);
	drop(&buffers, (uint64_t)b);
	pthread_mutex_unlock(&lock);
	real_DestroyBuffer(d, b, a);
}

// Memory stays mapped from the program's first vkMapMemory until it is freed: a program may unmap it before it records the copy.
VkResult q1_bc_map(VkDevice d, VkDeviceMemory m, VkDeviceSize off, VkDeviceSize size, VkMemoryMapFlags fl, PFN_vkMapMemory with, void **out)
{
	pthread_mutex_lock(&lock);
	struct obj *o = get(&memories, (uint64_t)m);
	char *map = o ? o->map : NULL;
	if (!map && with(d, m, 0, VK_WHOLE_SIZE, fl, (void **)&map) == VK_SUCCESS) {
		if ((o = put(&memories, (uint64_t)m)))
			o->map = map;
		else
			real_UnmapMemory(d, m);
	}
	pthread_mutex_unlock(&lock);
	if (!o)
		return with(d, m, off, size, fl, out);
	*out = map + off;
	return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL bc_MapMemory(VkDevice d, VkDeviceMemory m, VkDeviceSize off, VkDeviceSize size, VkMemoryMapFlags fl,
                                                   void **out)
{
	return q1_bc_map(d, m, off, size, fl, real_MapMemory, out);
}

void q1_bc_mapped(VkDeviceMemory m, void *start)
{
	pthread_mutex_lock(&lock);
	struct obj *o = put(&memories, (uint64_t)m);
	if (o)
		o->map = start;
	pthread_mutex_unlock(&lock);
}

void q1_bc_unmapped(VkDeviceMemory m)
{
	pthread_mutex_lock(&lock);
	drop(&memories, (uint64_t)m);
	pthread_mutex_unlock(&lock);
}

bool q1_bc_keeps(VkDeviceMemory m)
{
	pthread_mutex_lock(&lock);
	bool kept = get(&memories, (uint64_t)m) != NULL;
	pthread_mutex_unlock(&lock);
	return kept;
}

static VKAPI_ATTR void VKAPI_CALL bc_UnmapMemory(VkDevice d, VkDeviceMemory m)
{
	if (!q1_bc_keeps(m))
		real_UnmapMemory(d, m);
}

static VKAPI_ATTR void VKAPI_CALL bc_FreeMemory(VkDevice d, VkDeviceMemory m, const VkAllocationCallbacks *a)
{
	pthread_mutex_lock(&lock);
	drop(&memories, (uint64_t)m);
	pthread_mutex_unlock(&lock);
	real_FreeMemory(d, m, a); // unmaps it too
}

static VKAPI_ATTR VkResult VKAPI_CALL bc_AllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo *ai, VkCommandBuffer *out)
{
	VkResult r = real_AllocateCommandBuffers(d, ai, out);
	pthread_mutex_lock(&lock);
	for (uint32_t i = 0; r == VK_SUCCESS && i < ai->commandBufferCount; i++) {
		struct obj *o = put(&cmds, (uint64_t)out[i]);
		if (o) {
			o->pool = (uint64_t)ai->commandPool;
			o->mem = (uint64_t)d; // the device it belongs to
		}
	}
	pthread_mutex_unlock(&lock);
	return r;
}

static void recorded_again(VkCommandBuffer cb)
{
	pthread_mutex_lock(&lock);
	struct obj *o = get(&cmds, (uint64_t)cb);
	if (o)
		release(o);
	pthread_mutex_unlock(&lock);
}

static VKAPI_ATTR void VKAPI_CALL bc_FreeCommandBuffers(VkDevice d, VkCommandPool p, uint32_t n, const VkCommandBuffer *cb)
{
	for (uint32_t i = 0; i < n; i++) {
		recorded_again(cb[i]);
		pthread_mutex_lock(&lock);
		drop(&cmds, (uint64_t)cb[i]);
		pthread_mutex_unlock(&lock);
	}
	real_FreeCommandBuffers(d, p, n, cb);
}

static VKAPI_ATTR VkResult VKAPI_CALL bc_BeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo *bi)
{
	recorded_again(cb);
	pthread_mutex_lock(&lock);
	struct obj *o = get(&cmds, (uint64_t)cb);
	if (o) {
		o->once = bi->flags & VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		o->fence = 0;
	}
	pthread_mutex_unlock(&lock);
	return real_BeginCommandBuffer(cb, bi);
}

// DXVK records a command buffer again only when it needs one more: until then the staging would stay, and while a game loads
// that was 144 MB (Aperture Hand Lab, 2026-12-26). So what is submitted once is let go of as its fence is seen signalled.
static VKAPI_ATTR VkResult VKAPI_CALL bc_QueueSubmit(VkQueue q, uint32_t n, const VkSubmitInfo *si, VkFence fence)
{
	if (fence && holders) {
		pthread_mutex_lock(&lock);
		for (uint32_t i = 0; i < n; i++)
			for (uint32_t k = 0; k < si[i].commandBufferCount; k++) {
				struct obj *o = get(&cmds, (uint64_t)si[i].pCommandBuffers[k]);
				if (o && o->uses && o->once)
					o->fence = (uint64_t)fence;
			}
		pthread_mutex_unlock(&lock);
	}
	return real_QueueSubmit(q, n, si, fence);
}

static void signalled(uint32_t n, const VkFence *f)
{
	if (!holders)
		return;
	pthread_mutex_lock(&lock);
	for (unsigned s = 0; s < 1024; s++)
		for (struct obj *o = cmds.slot[s]; o; o = o->next)
			for (uint32_t i = 0; o->uses && o->fence && i < n; i++)
				if (o->fence == (uint64_t)f[i])
					release(o);
	pthread_mutex_unlock(&lock);
}

static VKAPI_ATTR VkResult VKAPI_CALL bc_WaitForFences(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t timeout)
{
	VkResult r = real_WaitForFences(d, n, f, all, timeout);
	if (r == VK_SUCCESS && (all || n == 1))
		signalled(n, f);
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL bc_GetFenceStatus(VkDevice d, VkFence f)
{
	VkResult r = real_GetFenceStatus(d, f);
	if (r == VK_SUCCESS)
		signalled(1, &f);
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL bc_ResetCommandBuffer(VkCommandBuffer cb, VkCommandBufferResetFlags f)
{
	recorded_again(cb);
	return real_ResetCommandBuffer(cb, f);
}

static void pool_released(VkCommandPool p, bool gone)
{
	pthread_mutex_lock(&lock);
	for (unsigned s = 0; s < 1024; s++)
		for (struct obj **o = &cmds.slot[s]; *o;) {
			struct obj *c = *o;
			if (c->pool != (uint64_t)p) {
				o = &c->next;
				continue;
			}
			release(c);
			if (gone) {
				*o = c->next;
				free(c->used);
				free(c);
			} else {
				o = &c->next;
			}
		}
	pthread_mutex_unlock(&lock);
}

static VKAPI_ATTR VkResult VKAPI_CALL bc_ResetCommandPool(VkDevice d, VkCommandPool p, VkCommandPoolResetFlags f)
{
	pool_released(p, false);
	return real_ResetCommandPool(d, p, f);
}

static VKAPI_ATTR void VKAPI_CALL bc_DestroyCommandPool(VkDevice d, VkCommandPool p, const VkAllocationCallbacks *a)
{
	pool_released(p, true);
	real_DestroyCommandPool(d, p, a);
}

static VKAPI_ATTR void VKAPI_CALL bc_CmdCopyBufferToImage(VkCommandBuffer cb, VkBuffer src, VkImage dst, VkImageLayout layout, uint32_t n,
                                                          const VkBufferImageCopy *regions)
{
	static atomic_int said_map, said_room;
	pthread_mutex_lock(&lock);
	struct obj *img = get(&images, (uint64_t)dst), *buf = img ? get(&buffers, (uint64_t)src) : NULL;
	struct obj *mem = buf ? get(&memories, buf->mem) : NULL;
	int f = img ? img->fmt : -1;
	uint32_t skip = img ? img->skip : 0;
	const char *from = mem ? mem->map + buf->off : NULL;
	pthread_mutex_unlock(&lock);
	if (f < 0 || !from) {
		if (f >= 0)
			say_once(&said_map, "a copy from memory the CPU does not see, left as it is");
		if (f >= 0 && table[f].wide) // more bytes would be read than there are
			return;
		if (!skip) {
			real_CmdCopyBufferToImage(cb, src, dst, layout, n, regions);
			return;
		}
		for (uint32_t i = 0; i < n; i++) {
			VkBufferImageCopy r = regions[i];
			if (r.imageSubresource.mipLevel < skip)
				continue;
			r.imageSubresource.mipLevel -= skip;
			real_CmdCopyBufferToImage(cb, src, dst, layout, 1, &r);
		}
		return;
	}
	for (uint32_t i = 0; i < n; i++) {
		VkBufferImageCopy r = regions[i];
		if (r.imageSubresource.mipLevel < skip)
			continue;
		r.imageSubresource.mipLevel -= skip;
		const uint32_t wide = table[f].wide, side = table[f].half ? 1 : 4;
		uint32_t bytes = table[f].half ? table[f].half : wide ? 16 : (uint32_t)q1_bc_block_bytes(table[f].codec);
		uint32_t w = (r.imageExtent.width + side - 1) / side, h = (r.imageExtent.height + side - 1) / side;
		uint32_t row = ((r.bufferRowLength ? r.bufferRowLength : r.imageExtent.width) + side - 1) / side;
		uint32_t height = ((r.bufferImageHeight ? r.bufferImageHeight : r.imageExtent.height) + side - 1) / side;
		uint32_t layers = r.imageSubresource.layerCount * r.imageExtent.depth;
		uint64_t one = (uint64_t)w * h * (wide ? 16 * wide : bytes), off = 0;
		pthread_mutex_lock(&lock);
		struct obj *c = get(&cmds, (uint64_t)cb);
		struct chunk *to = c ? staging((VkDevice)c->mem, c, one * layers, &off) : NULL;
		pthread_mutex_unlock(&lock);
		if (!to) {
			say_once(&said_room, "no room to rewrite one, left empty");
			continue;
		}
		for (uint32_t l = 0; l < layers; l++) {
			struct job j = {.half = table[f].half != 0,
			                .wide = wide,
			                .codec = table[f].codec,
			                .src = from + r.bufferOffset + (uint64_t)l * row * height * bytes,
			                .dst = to->map + off + l * one,
			                .w = w,
			                .rows = h,
			                .bytes = bytes,
			                .src_row = (uint64_t)row * bytes};
			convert(&j);
		}
		r.bufferOffset = off;
		r.bufferRowLength = wide ? w * 4 : 0; // whole blocks, of which a small mip shows a part
		r.bufferImageHeight = wide ? h * 4 : 0;
		real_CmdCopyBufferToImage(cb, to->buf, dst, layout, 1, &r);
	}
}

//! The barriers with the mips as ours, `*n` of them, to be freed; NULL when none needs it.
static VkImageMemoryBarrier *barriers(uint32_t *n, const VkImageMemoryBarrier *im)
{
	uint32_t i = 0, all = *n;
	while (i < all && !skipped(im[i].image))
		i++;
	VkImageMemoryBarrier *c = i < all ? malloc(all * sizeof(*c)) : NULL;
	if (!c)
		return NULL;
	for (*n = i = 0; i < all; i++) {
		c[*n] = im[i];
		uint32_t skip = skipped(im[i].image);
		*n += !skip || range(&c[*n].subresourceRange, skip);
	}
	return c;
}

static VKAPI_ATTR void VKAPI_CALL bc_CmdPipelineBarrier(VkCommandBuffer cb, VkPipelineStageFlags src, VkPipelineStageFlags dst,
                                                        VkDependencyFlags fl, uint32_t nm, const VkMemoryBarrier *m, uint32_t nb,
                                                        const VkBufferMemoryBarrier *b, uint32_t ni, const VkImageMemoryBarrier *im)
{
	VkImageMemoryBarrier *c = barriers(&ni, im);
	real_CmdPipelineBarrier(cb, src, dst, fl, nm, m, nb, b, ni, c ? c : im);
	free(c);
}

static VKAPI_ATTR void VKAPI_CALL bc_CmdWaitEvents(VkCommandBuffer cb, uint32_t ne, const VkEvent *e, VkPipelineStageFlags src,
                                                   VkPipelineStageFlags dst, uint32_t nm, const VkMemoryBarrier *m, uint32_t nb,
                                                   const VkBufferMemoryBarrier *b, uint32_t ni, const VkImageMemoryBarrier *im)
{
	VkImageMemoryBarrier *c = barriers(&ni, im);
	real_CmdWaitEvents(cb, ne, e, src, dst, nm, m, nb, b, ni, c ? c : im);
	free(c);
}

static VKAPI_ATTR void VKAPI_CALL bc_CmdCopyImage(VkCommandBuffer cb, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl, uint32_t n,
                                                  const VkImageCopy *regions)
{
	static atomic_int said, said_wide;
	pthread_mutex_lock(&lock);
	struct obj *from = get(&images, (uint64_t)src), *to = get(&images, (uint64_t)dst);
	bool mixed = !from != !to;
	uint32_t a = from ? table[from->fmt].wide : 0, b = to ? table[to->fmt].wide : 0;
	pthread_mutex_unlock(&lock);
	if (a != b) { // of two sizes: the driver would write past the end
		say_once(&said_wide, "a copy between a BC6H picture and one of another kind, left out");
		return;
	}
	if (mixed)
		say_once(&said, "a copy between a BC picture and one of another kind: the blocks are not rewritten");
	uint32_t s = skipped(src), t = skipped(dst);
	if (!s && !t) {
		real_CmdCopyImage(cb, src, sl, dst, dl, n, regions);
		return;
	}
	for (uint32_t i = 0; i < n; i++) {
		VkImageCopy r = regions[i];
		if (r.srcSubresource.mipLevel < s || r.dstSubresource.mipLevel < t)
			continue;
		r.srcSubresource.mipLevel -= s;
		r.dstSubresource.mipLevel -= t;
		real_CmdCopyImage(cb, src, sl, dst, dl, 1, &r);
	}
}

static VKAPI_ATTR void VKAPI_CALL bc_CmdCopyImageToBuffer(VkCommandBuffer cb, VkImage src, VkImageLayout layout, VkBuffer dst, uint32_t n,
                                                          const VkBufferImageCopy *regions)
{
	static atomic_int said, said_wide;
	pthread_mutex_lock(&lock);
	struct obj *o = get(&images, (uint64_t)src);
	bool one = o != NULL, wide = o && table[o->fmt].wide;
	pthread_mutex_unlock(&lock);
	if (wide) { // ours is larger than the program's buffer
		say_once(&said_wide, "a BC6H texture is read back, left out");
		return;
	}
	if (one)
		say_once(&said, "a texture is read back: the program gets it in our format, not in its own");
	uint32_t skip = skipped(src);
	if (!skip) {
		real_CmdCopyImageToBuffer(cb, src, layout, dst, n, regions);
		return;
	}
	for (uint32_t i = 0; i < n; i++) {
		VkBufferImageCopy r = regions[i];
		if (r.imageSubresource.mipLevel < skip)
			continue;
		r.imageSubresource.mipLevel -= skip;
		real_CmdCopyImageToBuffer(cb, src, layout, dst, 1, &r);
	}
}

static VKAPI_ATTR void VKAPI_CALL bc_CmdBlitImage(VkCommandBuffer cb, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl, uint32_t n,
                                                  const VkImageBlit *regions, VkFilter filter)
{
	uint32_t skip = skipped(src); // never the destination: nobody can blit into a compressed picture
	if (!skip) {
		real_CmdBlitImage(cb, src, sl, dst, dl, n, regions, filter);
		return;
	}
	for (uint32_t i = 0; i < n; i++) {
		VkImageBlit r = regions[i];
		uint32_t mip = r.srcSubresource.mipLevel, less = mip < skip ? skip - mip : 0;
		r.srcSubresource.mipLevel = mip + less - skip;
		for (int k = 0; k < 2; k++) { // from a missing mip: the same place in the largest there is
			VkOffset3D *o = &r.srcOffsets[k];
			o->x = o->x >> less ? o->x >> less : !!o->x;
			o->y = o->y >> less ? o->y >> less : !!o->y;
		}
		real_CmdBlitImage(cb, src, sl, dst, dl, 1, &r, filter);
	}
}

// ---- what the GPU is said to have

static VKAPI_ATTR void VKAPI_CALL bc_GetPhysicalDeviceFeatures(VkPhysicalDevice pd, VkPhysicalDeviceFeatures *f)
{
	real_GetPhysicalDeviceFeatures(pd, f);
	f->textureCompressionBC = VK_TRUE;
}

static VKAPI_ATTR void VKAPI_CALL bc_GetPhysicalDeviceFeatures2(VkPhysicalDevice pd, VkPhysicalDeviceFeatures2 *f)
{
	real_GetPhysicalDeviceFeatures2(pd, f);
	f->features.textureCompressionBC = VK_TRUE;
}

//! `own`: what the driver says of the format that is asked for. A program reads its vertices in that one, not in ours.
static void only_ours(VkFormat asked, VkFormatProperties *p, VkFormatFeatureFlags own)
{
	int f = find(asked);
	if (f < 0)
		return;
	p->linearTilingFeatures = 0; // rewritten on their way into an optimal image only
	p->bufferFeatures = table[f].half ? own : 0;
	if (table[f].wide) // what a compressed picture can do, not more
		p->optimalTilingFeatures &= VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
		                            VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
}

static VKAPI_ATTR void VKAPI_CALL bc_GetPhysicalDeviceFormatProperties(VkPhysicalDevice pd, VkFormat f, VkFormatProperties *p)
{
	real_GetPhysicalDeviceFormatProperties(pd, f, p);
	VkFormatFeatureFlags own = p->bufferFeatures;
	if (find(f) >= 0)
		real_GetPhysicalDeviceFormatProperties(pd, ours(f), p);
	only_ours(f, p, own);
}

static VKAPI_ATTR void VKAPI_CALL bc_GetPhysicalDeviceFormatProperties2(VkPhysicalDevice pd, VkFormat f, VkFormatProperties2 *p)
{
	real_GetPhysicalDeviceFormatProperties2(pd, f, p);
	VkFormatFeatureFlags own = p->formatProperties.bufferFeatures;
	if (find(f) >= 0)
		real_GetPhysicalDeviceFormatProperties2(pd, ours(f), p);
	only_ours(f, &p->formatProperties, own);
}

static VKAPI_ATTR VkResult VKAPI_CALL bc_GetPhysicalDeviceImageFormatProperties(VkPhysicalDevice pd, VkFormat f, VkImageType t,
                                                                                VkImageTiling ti, VkImageUsageFlags u, VkImageCreateFlags c,
                                                                                VkImageFormatProperties *p)
{
	if (find(f) >= 0 && ti != VK_IMAGE_TILING_OPTIMAL)
		return VK_ERROR_FORMAT_NOT_SUPPORTED;
	return real_GetPhysicalDeviceImageFormatProperties(pd, ours(f), t, ti, u, c, p);
}

static VKAPI_ATTR VkResult VKAPI_CALL bc_GetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice pd,
                                                                                 const VkPhysicalDeviceImageFormatInfo2 *i,
                                                                                 VkImageFormatProperties2 *p)
{
	if (find(i->format) >= 0 && i->tiling != VK_IMAGE_TILING_OPTIMAL)
		return VK_ERROR_FORMAT_NOT_SUPPORTED;
	VkPhysicalDeviceImageFormatInfo2 c = *i;
	c.format = ours(c.format);
	return real_GetPhysicalDeviceImageFormatProperties2(pd, &c, p);
}

void q1_bc_device(VkPhysicalDevice pd, VkDevice d, PFN_vkGetInstanceProcAddr gipa, VkInstance in, PFN_vkGetDeviceProcAddr gdpa)
{
	if (!q1_bc_on())
		return;
	static pthread_once_t once = PTHREAD_ONCE_INIT;
	pthread_once(&once, q1_bc6h_init);
	PFN_vkGetPhysicalDeviceMemoryProperties mp = (PFN_vkGetPhysicalDeviceMemoryProperties)gipa(in, "vkGetPhysicalDeviceMemoryProperties");
	mp(pd, &props);
	// the staging is ours to make even if the program never asks for one of these
#define D(n) real_##n = (PFN_vk##n)gdpa(d, "vk" #n);
	D(CreateBuffer) D(DestroyBuffer) D(GetBufferMemoryRequirements) D(AllocateMemory) D(FreeMemory) D(MapMemory) D(UnmapMemory) D(BindBufferMemory)
#undef D
	fprintf(stderr, "quest1_vkshim: BC1 to BC5 and BC7 textures rewritten as ETC2 and EAC, BC6H unpacked\n");
}

void q1_bc_device_destroyed(VkDevice d)
{
	pthread_mutex_lock(&lock);
	for (struct chunk *c = chunks, *n; c; c = n) {
		n = c->next;
		if (c->dev == d)
			chunk_free(c);
	}
	for (unsigned s = 0; s < 1024; s++)
		for (struct obj *o = cmds.slot[s]; o; o = o->next)
			if (o->mem == (uint64_t)d && o->uses) {
				o->uses = 0;
				holders--;
			}
	pthread_mutex_unlock(&lock);
}

PFN_vkVoidFunction q1_bc_proc(const char *name, PFN_vkVoidFunction next)
{
	if (!next || !q1_bc_on() || strncmp(name, "vk", 2))
		return next;
#define X(n)                                                                                                           \
	if (!strcmp(name + 2, #n) || !strcmp(name + 2, #n "KHR")) {                                                     \
		real_##n = (PFN_vk##n)next;                                                                            \
		return (PFN_vkVoidFunction)bc_##n;                                                                     \
	}
#define bc_AllocateMemory real_AllocateMemory // known to the staging only
	FNS(X)
#undef bc_AllocateMemory
#undef X
	return next;
}
