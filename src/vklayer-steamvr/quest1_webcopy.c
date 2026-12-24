// quest1_webcopy: the pages of SteamVR's web helper (the VR settings) copied in pieces, and only where they changed.
// Part of quest1_compat.c (included by it, before quest1_compat_entries.c: one translation unit).
//
// vrwebhelper has its pages drawn on the CPU: Chromium gives it each picture of a page and the places that changed, it writes their rows into a
// linear image, and vrclient copies that image into the texture shared with vrcompositor, whole: 1860x2048 in one vkCmdCopyImage, 4.09 ms of
// the GPU. The GPU gives way to another program between two batches, not within one, and at 104 Hz (9.62 ms) Monado's warp has no 4 ms to spare:
// in SteamVR's home, where it takes 5.3 ms, 2 of its pictures in 6 s came a vsync late with the settings at rest, 330 and 382 while they scrolled
// (21 pictures a second), 160 and 140 in the camera test (9 a second) (2026-12-24, docs/performance.md; issue #34).
//
// So such a copy is made of what changed since the last one into that same texture, in pieces of 0.7 ms at most (quest1_webcopy.h), each
// submitted by itself, as Steam's page is (src/v4l2shim/quest1_strips.h). The first piece stays in vrclient's command buffer. The others follow
// in command buffers of the layer's, and what vrclient's submission signals is signalled by the last of them.
//
// What vrclient records (SteamVR 2.19.3, traced on the headset 2026-12-24): a barrier on the texture, the copy of the page into its first level
// (it has 11 mip levels, the others are not written here), a barrier that gives the texture to vrcompositor (queue family EXTERNAL), each in a
// call of its own, then the end; one command buffer a submission, which signals two semaphores and a fence. Two textures take turns. The page
// itself gets no barrier. The barrier that gives the texture away is put after the last piece.
//
// What changed is known from vrwebhelper's own memcpy calls, row by row, while the page's memory is mapped: its entry for memcpy in its table
// of imported functions (in this process's memory, no file is touched) leads here. Without it, or with rows that do not look like a page's, the
// whole page counts as changed.
//
// Only a copy of this shape is touched: in vrwebhelper, from a linear image it wrote through a mapping, whole, into a texture of the same size,
// one region. Any other goes through as it came.

#include "quest1_webcopy.h"

#include <elf.h>
#include <link.h>

#define QWC_PAGES 8    //!< linear images
#define QWC_TEXTURES 24 //!< textures they are copied into
#define QWC_PICTURES 4 //!< copies on their way at once
#define QWC_PIECES 16

struct qwc_page
{
	VkImage image; //!< VK_NULL_HANDLE: free
	VkDeviceMemory memory;
	VkDeviceSize offset;
	uint32_t w, h;
	VkFormat format;
	bool written;
};

struct qwc_texture
{
	VkImage image; //!< VK_NULL_HANDLE: free
	uint32_t w, h;
	VkImage page;         //!< whose picture it holds, VK_NULL_HANDLE: nobody's
	VkImageLayout layout; //!< as the last command buffer left it
	struct q1_web_damage damage; //!< what changed in the page since
};

struct qwc_picture
{
	int state; //!< 0 free, 1 being recorded (cb), 2 submitted (fence)
	VkCommandBuffer cb; //!< vrclient's
	int texture;
	VkImage page;
	VkImageLayout page_copy, page_after, copy, after; //!< the layouts for the copy, and those the command buffer leaves
	bool held; //!< the barrier after the copy, not recorded yet
	VkImageMemoryBarrier give;
	VkPipelineStageFlags give_src, give_dst;
	VkDependencyFlags give_dep;
	uint32_t n; //!< pieces after the first
	struct q1_web_rect piece[QWC_PIECES];
	VkCommandBuffer own[QWC_PIECES];
	VkFence fence;
};

static struct
{
	pthread_mutex_t lock;
	struct qwc_page page[QWC_PAGES];
	struct qwc_texture tex[QWC_TEXTURES];
	struct qwc_picture pic[QWC_PICTURES];
	VkDevice device; //!< the pool's
	VkCommandPool pool;
	bool off; //!< vrclient does not submit as it did: every copy goes through as it came
	// the mapping being written
	int mapped; //!< its page, -1: none
	const char *at;
	VkSubresourceLayout lay;
	struct q1_web_damage now;
	bool odd; //!< rows that are not a page's
	uint64_t since; //!< for the log, and what was done since
	struct qwc_done { uint64_t copies, pieces, pixels, whole; } done;
} qwc = {.lock = PTHREAD_MUTEX_INITIALIZER, .mapped = -1};
static _Atomic uintptr_t qwc_lo, qwc_hi; //!< the mapping

static bool qwc_on(void)
{
	static int on = -1;
	if (on < 0)
		on = !strcmp(program_invocation_short_name, "vrwebhelper");
	return on;
}

// --- what changed ------------------------------------------------------------------------------------

//! vrwebhelper's memcpy.
static void *qwc_memcpy(void *to, const void *from, size_t n)
{
	const uintptr_t p = (uintptr_t)to;
	if (p >= atomic_load_explicit(&qwc_lo, memory_order_acquire) && p < atomic_load_explicit(&qwc_hi, memory_order_relaxed)) {
		pthread_mutex_lock(&qwc.lock);
		if (qwc.mapped >= 0 && qwc.lay.rowPitch) {
			const struct qwc_page *g = &qwc.page[qwc.mapped];
			const uint64_t off = (uint64_t)((const char *)to - qwc.at) - qwc.lay.offset, x = off % qwc.lay.rowPitch, y = off / qwc.lay.rowPitch;
			if (x % 4 || n % 4 || x + n > (uint64_t)g->w * 4 || y >= g->h)
				qwc.odd = true;
			else
				q1_web_add(&qwc.now, (struct q1_web_rect){(int32_t)(x / 4), (int32_t)y, (int32_t)((x + n) / 4), (int32_t)y + 1});
		}
		pthread_mutex_unlock(&qwc.lock);
	}
	return memcpy(to, from, n);
}

#ifdef __aarch64__
#define QWC_SLOTS(t) ((t) == R_AARCH64_JUMP_SLOT || (t) == R_AARCH64_GLOB_DAT)
#else
#define QWC_SLOTS(t) ((t) == R_X86_64_JUMP_SLOT || (t) == R_X86_64_GLOB_DAT)
#endif

//! The first object is the program itself: its entry for memcpy, in `data`.
static int qwc_find(struct dl_phdr_info *o, size_t size, void *data)
{
	const ElfW(Dyn) *dyn = NULL;
	for (int i = 0; i < o->dlpi_phnum; i++)
		if (o->dlpi_phdr[i].p_type == PT_DYNAMIC)
			dyn = (const ElfW(Dyn) *)(o->dlpi_addr + o->dlpi_phdr[i].p_vaddr);
	const ElfW(Sym) *sym = NULL;
	const char *str = NULL;
	const ElfW(Rela) *table[2] = {NULL, NULL};
	size_t bytes[2] = {0, 0};
	for (; dyn && dyn->d_tag != DT_NULL; dyn++) // (glibc has made the addresses absolute)
		switch (dyn->d_tag) {
		case DT_SYMTAB: sym = (const ElfW(Sym) *)dyn->d_un.d_ptr; break;
		case DT_STRTAB: str = (const char *)dyn->d_un.d_ptr; break;
		case DT_JMPREL: table[0] = (const ElfW(Rela) *)dyn->d_un.d_ptr; break;
		case DT_PLTRELSZ: bytes[0] = dyn->d_un.d_val; break;
		case DT_RELA: table[1] = (const ElfW(Rela) *)dyn->d_un.d_ptr; break;
		case DT_RELASZ: bytes[1] = dyn->d_un.d_val; break;
		}
	for (int k = 0; k < 2 && sym && str; k++)
		for (size_t i = 0; table[k] && i < bytes[k] / sizeof(ElfW(Rela)); i++) {
			const ElfW(Rela) *r = &table[k][i];
			if (QWC_SLOTS(ELF64_R_TYPE(r->r_info)) && !strcmp(str + sym[ELF64_R_SYM(r->r_info)].st_name, "memcpy")) {
				*(void ***)data = (void **)(o->dlpi_addr + r->r_offset);
				return 1;
			}
		}
	return 1;
}

static void qwc_hook(void)
{
	static bool tried;
	if (tried)
		return;
	tried = true;
	void **slot = NULL;
	dl_iterate_phdr(qwc_find, &slot);
	const uintptr_t size = (uintptr_t)sysconf(_SC_PAGESIZE), page = (uintptr_t)slot / size * size;
	// (the table may be read-only since the program started; it stays writable after, for another library's sake that wants the same)
	if (!slot || mprotect((void *)page, size, PROT_READ | PROT_WRITE)) {
		LOG("web page: the program's memcpy not found: a page is copied whole each time\n");
		return;
	}
	__atomic_store_n(slot, (void *)qwc_memcpy, __ATOMIC_RELEASE);
	LOG("web page: copied in pieces, and only where it changed\n");
}

static VKAPI_ATTR VkResult VKAPI_CALL qwc_CreateImage(VkDevice device, const VkImageCreateInfo *ci, const VkAllocationCallbacks *alloc, VkImage *out)
{
	VkResult r = CreateImage(device, ci, alloc, out);
	if (r != VK_SUCCESS || ci->imageType != VK_IMAGE_TYPE_2D || ci->arrayLayers != 1 || ci->samples != VK_SAMPLE_COUNT_1_BIT)
		return r;
	switch (ci->format) { // four bytes a pixel
	case VK_FORMAT_R8G8B8A8_UNORM:
	case VK_FORMAT_R8G8B8A8_SRGB:
	case VK_FORMAT_B8G8R8A8_UNORM:
	case VK_FORMAT_B8G8R8A8_SRGB: break;
	default: return r;
	}
	pthread_mutex_lock(&qwc.lock);
	if (ci->tiling == VK_IMAGE_TILING_LINEAR) {
		for (int i = 0; i < QWC_PAGES; i++)
			if (!qwc.page[i].image) {
				qwc.page[i] = (struct qwc_page){.image = *out, .w = ci->extent.width, .h = ci->extent.height, .format = ci->format};
				break;
			}
	} else {
		for (int i = 0; i < QWC_TEXTURES; i++)
			if (!qwc.tex[i].image) {
				qwc.tex[i] = (struct qwc_texture){.image = *out, .w = ci->extent.width, .h = ci->extent.height};
				break;
			}
	}
	pthread_mutex_unlock(&qwc.lock);
	return r;
}

static VKAPI_ATTR void VKAPI_CALL qwc_DestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks *alloc)
{
	pthread_mutex_lock(&qwc.lock);
	for (int i = 0; image && i < QWC_PAGES; i++)
		if (qwc.page[i].image == image) {
			qwc.page[i] = (struct qwc_page){0};
			if (qwc.mapped == i) {
				atomic_store(&qwc_hi, 0);
				qwc.mapped = -1;
			}
		}
	for (int i = 0; image && i < QWC_TEXTURES; i++) {
		if (qwc.tex[i].image == image)
			qwc.tex[i] = (struct qwc_texture){0};
		if (qwc.tex[i].page == image)
			qwc.tex[i].page = VK_NULL_HANDLE;
	}
	pthread_mutex_unlock(&qwc.lock);
	DestroyImage(device, image, alloc);
}

static VKAPI_ATTR VkResult VKAPI_CALL qwc_BindImageMemory(VkDevice device, VkImage image, VkDeviceMemory memory, VkDeviceSize offset)
{
	VkResult r = BindImageMemory(device, image, memory, offset);
	pthread_mutex_lock(&qwc.lock);
	for (int i = 0; r == VK_SUCCESS && i < QWC_PAGES; i++)
		if (qwc.page[i].image == image) {
			qwc.page[i].memory = memory;
			qwc.page[i].offset = offset;
		}
	pthread_mutex_unlock(&qwc.lock);
	return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL qwc_MapMemory(VkDevice device, VkDeviceMemory m, VkDeviceSize off, VkDeviceSize size, VkMemoryMapFlags f,
                                                    void **pp)
{
	VkResult r = MapMemory(device, m, off, size, f, pp);
	if (r != VK_SUCCESS)
		return r;
	pthread_mutex_lock(&qwc.lock);
	for (int i = 0; i < QWC_PAGES; i++) {
		struct qwc_page *g = &qwc.page[i];
		if (!g->image || g->memory != m)
			continue;
		qwc_hook();
		const VkImageSubresource sub = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0};
		device_of(device)->GetImageSubresourceLayout(device, g->image, &sub, &qwc.lay);
		qwc.mapped = i;
		qwc.at = (const char *)*pp + g->offset - off;
		qwc.now.n = 0;
		qwc.odd = off > g->offset;
		atomic_store(&qwc_lo, (uintptr_t)qwc.at + qwc.lay.offset);
		atomic_store(&qwc_hi, (uintptr_t)qwc.at + qwc.lay.offset + qwc.lay.rowPitch * g->h);
		break;
	}
	pthread_mutex_unlock(&qwc.lock);
	return r;
}

static VKAPI_ATTR void VKAPI_CALL qwc_UnmapMemory(VkDevice device, VkDeviceMemory m)
{
	pthread_mutex_lock(&qwc.lock);
	if (qwc.mapped >= 0 && qwc.page[qwc.mapped].memory == m) {
		struct qwc_page *g = &qwc.page[qwc.mapped];
		if (qwc.odd || !qwc.now.n) { // (not seen how it was written)
			qwc.now.n = 0;
			q1_web_add(&qwc.now, (struct q1_web_rect){0, 0, (int32_t)g->w, (int32_t)g->h});
		}
		g->written = true;
		for (int i = 0; i < QWC_TEXTURES; i++)
			if (qwc.tex[i].image && qwc.tex[i].page == g->image)
				q1_web_add_all(&qwc.tex[i].damage, &qwc.now);
		atomic_store(&qwc_hi, 0);
		qwc.mapped = -1;
	}
	pthread_mutex_unlock(&qwc.lock);
	UnmapMemory(device, m);
}

// --- the copy ----------------------------------------------------------------------------------------

//! Call with the lock held.
static int qwc_texture_of(VkImage image)
{
	for (int i = 0; image && i < QWC_TEXTURES; i++)
		if (qwc.tex[i].image == image)
			return i;
	return -1;
}

//! Call with the lock held: the picture that vrclient's command buffer is recording, or NULL.
static struct qwc_picture *qwc_picture_of(VkCommandBuffer cb)
{
	for (int i = 0; i < QWC_PICTURES; i++)
		if (qwc.pic[i].state == 1 && qwc.pic[i].cb == cb)
			return &qwc.pic[i];
	return NULL;
}

//! Call with the lock held: a picture whose command buffers are done, with them made; NULL: none.
static struct qwc_picture *qwc_take(struct device *d)
{
	if (qwc.pool && qwc.device != d->handle)
		return NULL; // (vrwebhelper has one device)
	if (!qwc.pool) {
		const VkCommandPoolCreateInfo ci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
		                                    d->q0_family};
		if (!d->has_q0 || ((PFN_vkCreateCommandPool)d->gdpa(d->handle, "vkCreateCommandPool"))(d->handle, &ci, NULL, &qwc.pool) != VK_SUCCESS) {
			qwc.pool = VK_NULL_HANDLE;
			return NULL;
		}
		qwc.device = d->handle;
	}
	for (int i = 0; i < QWC_PICTURES; i++) {
		struct qwc_picture *p = &qwc.pic[i];
		if (p->state == 1 || (p->state == 2 && d->GetFenceStatus(d->handle, p->fence) != VK_SUCCESS))
			continue;
		p->state = 0;
		if (!p->fence) {
			const VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, 0};
			const VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, qwc.pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY,
			                                        QWC_PIECES};
			if (d->CreateFence(d->handle, &fi, NULL, &p->fence) != VK_SUCCESS) {
				p->fence = VK_NULL_HANDLE;
				return NULL;
			}
			if (d->AllocateCommandBuffers(d->handle, &ai, p->own) != VK_SUCCESS) {
				d->DestroyFence(d->handle, p->fence, NULL);
				p->fence = VK_NULL_HANDLE;
				return NULL;
			}
		} else {
			d->ResetFences(d->handle, 1, &p->fence);
		}
		return p;
	}
	return NULL;
}

//! Call with the lock held: what was done, in the log.
static void qwc_say(uint64_t now)
{
	const struct qwc_done *d = &qwc.done;
	if (d->copies)
		LOG("web page: %llu copies in %.1f s, %llu pieces, %.1f%% of the pixels\n", (unsigned long long)d->copies, (now - qwc.since) / 1e9,
		    (unsigned long long)d->pieces, 100.0 * d->pixels / d->whole);
	qwc.since = now;
	qwc.done = (struct qwc_done){0};
}

static void qwc_copy_piece(struct device *d, VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage t, VkImageLayout tl, struct q1_web_rect r)
{
	static PFN_vkCmdCopyImage copy;
	if (!copy)
		copy = (PFN_vkCmdCopyImage)d->gdpa(d->handle, "vkCmdCopyImage");
	const VkImageSubresourceLayers layer = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	const VkImageCopy c = {layer, {r.x0, r.y0, 0}, layer, {r.x0, r.y0, 0}, {(uint32_t)(r.x1 - r.x0), (uint32_t)(r.y1 - r.y0), 1}};
	copy(cb, s, sl, t, tl, 1, &c);
}

static VKAPI_ATTR void VKAPI_CALL qwc_CmdCopyImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage t, VkImageLayout tl, uint32_t n,
                                                   const VkImageCopy *r)
{
	struct device *d = device_of(cb);
	pthread_mutex_lock(&qwc.lock);
	const int k = qwc_texture_of(t);
	struct qwc_texture *e = k >= 0 ? &qwc.tex[k] : NULL;
	const struct qwc_page *g = NULL;
	for (int i = 0; i < QWC_PAGES; i++)
		if (s && qwc.page[i].image == s)
			g = &qwc.page[i];
	bool ours = !qwc.off && e && g && g->written && g->w == e->w && g->h == e->h && n == 1 && !qwc_picture_of(cb);
	if (ours) {
		const VkImageSubresourceLayers *a = &r->srcSubresource, *b = &r->dstSubresource;
		ours = !a->mipLevel && !b->mipLevel && !a->baseArrayLayer && !b->baseArrayLayer && a->layerCount == 1 && b->layerCount == 1 &&
		       !r->srcOffset.x && !r->srcOffset.y && !r->dstOffset.x && !r->dstOffset.y && r->extent.width == g->w && r->extent.height == g->h;
	}
	struct qwc_picture *p = ours ? qwc_take(d) : NULL;
	if (p) {
		if (e->page != s) {
			e->damage.n = 0;
			q1_web_add(&e->damage, (struct q1_web_rect){0, 0, (int32_t)g->w, (int32_t)g->h});
		}
		struct q1_web_rect piece[QWC_PIECES + 1];
		const uint32_t pieces = q1_web_pieces(&e->damage, (int32_t)g->w, (int32_t)g->h, piece, QWC_PIECES + 1);
		if (pieces || !e->damage.n) {
			for (uint32_t i = 0; i < pieces; i++)
				qwc.done.pixels += (uint64_t)q1_web_area(piece[i]);
			qwc.done.copies++;
			qwc.done.pieces += pieces;
			qwc.done.whole += (uint64_t)g->w * g->h;
			p->state = 1;
			p->cb = cb;
			p->texture = k;
			p->page = s;
			p->page_copy = p->page_after = sl;
			p->copy = p->after = tl;
			p->n = pieces ? pieces - 1 : 0;
			p->held = false;
			memcpy(p->piece, piece + 1, p->n * sizeof(piece[0]));
			e->page = s;
			e->layout = tl;
			e->damage.n = 0;
			const uint64_t now = now_ns();
			if (!qwc.since)
				qwc.since = now;
			if (now - qwc.since > 5000000000ull)
				qwc_say(now);
			pthread_mutex_unlock(&qwc.lock);
			if (pieces)
				qwc_copy_piece(d, cb, s, sl, t, tl, piece[0]);
			return;
		}
	}
	if (e) { // written by a copy that goes through as it came
		const bool all = ours && g;
		e->page = all ? s : VK_NULL_HANDLE;
		e->layout = tl;
		e->damage.n = 0;
	}
	pthread_mutex_unlock(&qwc.lock);
	((PFN_vkCmdCopyImage)d->gdpa(d->handle, "vkCmdCopyImage"))(cb, s, sl, t, tl, n, r);
}

static VKAPI_ATTR void VKAPI_CALL qwc_CmdPipelineBarrier(VkCommandBuffer cb, VkPipelineStageFlags src, VkPipelineStageFlags dst, VkDependencyFlags dep,
                                                         uint32_t nm, const VkMemoryBarrier *m, uint32_t nb, const VkBufferMemoryBarrier *b, uint32_t ni,
                                                         const VkImageMemoryBarrier *im)
{
	VkImageMemoryBarrier kept[8];
	pthread_mutex_lock(&qwc.lock);
	struct qwc_picture *p = qwc_picture_of(cb);
	if (p && p->n && !p->held && !nm && !nb && ni == 1 && !im->pNext && im->image == qwc.tex[p->texture].image && im->oldLayout == p->copy) {
		p->held = true; // recorded after the last piece
		p->give = *im;
		p->give_src = src, p->give_dst = dst, p->give_dep = dep;
		qwc.tex[p->texture].layout = im->newLayout;
		pthread_mutex_unlock(&qwc.lock);
		return;
	}
	if (p && p->held) { // not the last thing in there: it goes where it was
		p->held = false;
		p->after = p->give.newLayout;
		CmdPipelineBarrier(cb, p->give_src, p->give_dst, p->give_dep, 0, NULL, 0, NULL, 1, &p->give);
	}
	for (uint32_t i = 0; i < ni; i++) {
		if (p && im[i].image == p->page)
			p->page_after = im[i].newLayout;
		const int k = qwc_texture_of(im[i].image);
		if (k < 0)
			continue;
		struct qwc_texture *e = &qwc.tex[k];
		// vrclient may say that it does not need what the texture holds: it is needed now
		if (e->page && im[i].oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && im[i].newLayout != VK_IMAGE_LAYOUT_UNDEFINED && ni <= 8) {
			if (im != kept) {
				memcpy(kept, im, ni * sizeof(*im));
				im = kept;
			}
			kept[i].oldLayout = e->layout;
		}
		e->layout = im[i].newLayout;
		if (p && p->texture == k)
			p->after = im[i].newLayout;
	}
	pthread_mutex_unlock(&qwc.lock);
	CmdPipelineBarrier(cb, src, dst, dep, nm, m, nb, b, ni, im);
}

static VKAPI_ATTR VkResult VKAPI_CALL qwc_EndCommandBuffer(VkCommandBuffer cb)
{
	struct device *d = device_of(cb);
	const PFN_vkEndCommandBuffer end = (PFN_vkEndCommandBuffer)d->gdpa(d->handle, "vkEndCommandBuffer");
	const PFN_vkCmdPipelineBarrier barrier = (PFN_vkCmdPipelineBarrier)d->gdpa(d->handle, "vkCmdPipelineBarrier");
	pthread_mutex_lock(&qwc.lock);
	struct qwc_picture *p = qwc_picture_of(cb);
	for (uint32_t i = 0; p && i < p->n; i++) {
		const VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL};
		const VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		const VkImage t = qwc.tex[p->texture].image;
		d->BeginCommandBuffer(p->own[i], &bi);
		if (p->held) { // the texture is as the copy left it
			const VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT};
			barrier(p->own[i], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
			qwc_copy_piece(d, p->own[i], p->page, p->page_copy, t, p->copy, p->piece[i]);
			if (i + 1 == p->n)
				barrier(p->own[i], p->give_src, p->give_dst, p->give_dep, 0, NULL, 0, NULL, 1, &p->give);
			end(p->own[i]);
			continue;
		}
		VkImageMemoryBarrier im[2] = {{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, p->page_after,
		                               p->page_copy, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, p->page, all},
		                              {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, p->after,
		                               p->copy, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, t, all}};
		barrier(p->own[i], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 2, im);
		qwc_copy_piece(d, p->own[i], p->page, p->page_copy, t, p->copy, p->piece[i]);
		for (int j = 0; j < 2; j++) {
			const VkImageLayout l = im[j].oldLayout;
			im[j].oldLayout = im[j].newLayout;
			im[j].newLayout = l;
			im[j].srcAccessMask = im[j].dstAccessMask;
			im[j].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		}
		barrier(p->own[i], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 2, im);
		end(p->own[i]);
	}
	pthread_mutex_unlock(&qwc.lock);
	return end(cb);
}

static VKAPI_ATTR VkResult VKAPI_CALL qwc_BeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo *bi)
{
	pthread_mutex_lock(&qwc.lock);
	struct qwc_picture *p = qwc_picture_of(cb);
	if (p) { // never submitted: its texture has not got what it was to get
		qwc.tex[p->texture].page = VK_NULL_HANDLE;
		p->state = 0;
	}
	pthread_mutex_unlock(&qwc.lock);
	return BeginCommandBuffer(cb, bi);
}

//! vkQueueSubmit, before its jobs are handed over: the pieces of the pictures in it, each a job after them. How many jobs were added;
//! the submission's fence goes to the last piece.
static uint32_t qwc_submit(VkQueue queue, struct submit_job **last, uint32_t n, const VkSubmitInfo *submits)
{
	if (!qwc_on())
		return 0;
	struct submit_job *const given = *last;
	uint32_t added = 0, pictures = 0;
	VkFence mine[QWC_PICTURES];
	pthread_mutex_lock(&qwc.lock);
	for (uint32_t s = 0; s < n; s++)
		for (uint32_t c = 0; c < submits[s].commandBufferCount; c++) {
			struct qwc_picture *p = qwc_picture_of(submits[s].pCommandBuffers[c]);
			if (!p)
				continue;
			struct submit_job *const app = *last;
			const bool alone = n == 1 && app->nbatches == 1;
			struct submit_job *end = app;
			for (uint32_t i = 0; i < p->n; i++) {
				const VkSubmitInfo one = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &p->own[i], 0, NULL};
				struct submit_job *j = job_build(queue, 1, &one);
				if (!j) { // (no memory: these places are copied with the next picture)
					qwc.tex[p->texture].page = VK_NULL_HANDLE;
					break;
				}
				end = end->next = j;
				added++;
			}
			if (end != app && alone) { // what the submission signals, when all of it is done
				struct batch *a = &app->batches[0], *b = &end->batches[0];
				VkSemaphore *sems = b->signal_sems;
				struct timeline_op *ops = b->signals;
				b->signal_sems = a->signal_sems, b->signals = a->signals, b->nsignals = a->nsignals;
				b->info.pSignalSemaphores = b->signal_sems, b->info.signalSemaphoreCount = a->info.signalSemaphoreCount;
				a->signal_sems = sems, a->signals = ops, a->nsignals = 0;
				a->info.pSignalSemaphores = sems, a->info.signalSemaphoreCount = 0;
				end->needs_fence = app->needs_fence;
				app->needs_fence = false;
			} else if (end != app) {
				qwc.off = true;
				LOG("web page: submitted with others (%u, %u): from now on copied as it comes\n", n, submits[s].commandBufferCount);
			}
			*last = end;
			p->state = 2;
			mine[pictures++] = p->fence; // (each is there once: its state was 1)
		}
	const VkFence fence = given->app_fence;
	given->app_fence = VK_NULL_HANDLE;
	(*last)->app_fence = fence;
	for (uint32_t i = 0; i < pictures; i++) { // each picture's own fence, for its command buffers
		struct submit_job *j = job_build(queue, 0, NULL);
		if (!j) // (never signalled: the picture is not used again)
			break;
		j->app_fence = mine[i];
		*last = (*last)->next = j;
		added++;
	}
	pthread_mutex_unlock(&qwc.lock);
	return added;
}

//! vkDestroyDevice, once its queue is empty.
static void qwc_device_gone(struct device *d)
{
	pthread_mutex_lock(&qwc.lock);
	if (qwc.pool && qwc.device == d->handle) {
		qwc_say(now_ns());
		for (int i = 0; i < QWC_PICTURES; i++) {
			if (qwc.pic[i].fence)
				d->DestroyFence(d->handle, qwc.pic[i].fence, NULL);
			qwc.pic[i] = (struct qwc_picture){0};
		}
		d->DestroyCommandPool(d->handle, qwc.pool, NULL);
		qwc.pool = VK_NULL_HANDLE;
		qwc.device = VK_NULL_HANDLE;
	}
	pthread_mutex_unlock(&qwc.lock);
}

static PFN_vkVoidFunction qwc_proc(const char *name)
{
	if (!qwc_on())
		return NULL;
#define W(n) if (strcmp(name, "vk" #n) == 0) return (PFN_vkVoidFunction)qwc_##n;
	W(CreateImage)
	W(DestroyImage)
	W(BindImageMemory)
	W(MapMemory)
	W(UnmapMemory)
	W(CmdCopyImage)
	W(CmdPipelineBarrier)
	W(BeginCommandBuffer)
	W(EndCommandBuffer)
#undef W
	return NULL;
}
