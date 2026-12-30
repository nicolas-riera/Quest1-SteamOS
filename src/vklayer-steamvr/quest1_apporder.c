// quest1_apporder: which texture each of a game's submissions writes, told to vrcompositor (quest1_app_order.h, issue #224).
// Part of quest1_compat.c and quest1_android.c (included by them before quest1_compat_submit.c: one translation unit).
//
// vrcompositor makes the textures and gives them to vrclient in the game, as files. The game's side keeps a duplicate of each file until the image goes,
// and writes its number and the count of the last submission that wrote the texture into the page of quest1_app_done.h. vrcompositor's side asks the
// kernel whether that file and its own texture's are the same one (kcmp: both run as the same user): once a texture, then it knows its place in the page (quest1_apporder_read.c).
//
// Which texture a submission writes: vrclient draws into it, in a render pass of its own, with no barrier that would say so (traced on the headset,
// SteamVR 2.19.3, 2026-12-26; the pages of SteamVR's web helper are copied and handed over by a barrier instead). So the framebuffers are known by
// the views they are made of, and the views by their image.

#include "quest1_app_order.h"

#include <fcntl.h>
#include <sys/syscall.h>

static bool qdb_vrlink(void); // quest1_modifier.c

static struct
{
	pthread_mutex_t lock;
	_Atomic uint32_t n; //!< textures held
	uint32_t ids;
	struct
	{
		VkImage img;
		int fd;
		uint32_t id; //!< 0: free
		uint64_t wrote;
	} tex[Q1_APP_TEXTURES];
	struct
	{
		VkCommandBuffer cb;
		uint64_t mask; //!< of the textures that it writes
	} cb[16];
	unsigned next;
	struct
	{
		VkImageView view;
		int tex;
	} view[128];
	unsigned next_view;
	struct
	{
		VkFramebuffer fb;
		uint64_t mask;
	} fb[128];
	unsigned next_fb;
	uint64_t pending; //!< written by what was submitted since the last picture
} qor = {PTHREAD_MUTEX_INITIALIZER};

//! vrclient has made an image of a file that vrcompositor gave it. fd: a duplicate; true: kept here
static bool qor_keep(VkImage img, int fd)
{
	bool kept = false;
	pthread_mutex_lock(&qor.lock);
	for (int i = 0; i < Q1_APP_TEXTURES && img && !kept; i++)
		if (!qor.tex[i].id) {
			qor.tex[i].img = img;
			qor.tex[i].fd = fd;
			qor.tex[i].id = ++qor.ids;
			qor.tex[i].wrote = 0;
			atomic_fetch_add(&qor.n, 1);
			kept = true;
		}
	pthread_mutex_unlock(&qor.lock);
	return kept;
}

//! vkDestroyImage: its memory must not live on through us
static void qor_forget_image(VkImage img)
{
	if (!atomic_load(&qor.n))
		return;
	pthread_mutex_lock(&qor.lock);
	for (int i = 0; i < Q1_APP_TEXTURES; i++)
		if (qor.tex[i].id && qor.tex[i].img == img) {
			close(qor.tex[i].fd);
			qor.tex[i].id = 0;
			atomic_fetch_sub(&qor.n, 1);
		}
	pthread_mutex_unlock(&qor.lock);
}

//! With qor.lock held: this command buffer writes these textures
static void qor_writes(VkCommandBuffer cb, uint64_t mask)
{
	unsigned c = 0;
	while (c < 16 && qor.cb[c].cb != cb)
		c++;
	if (c == 16) {
		c = qor.next++ % 16;
		qor.cb[c].cb = cb;
		qor.cb[c].mask = 0;
	}
	qor.cb[c].mask |= mask;
}

//! vkCmdPipelineBarrier: a texture handed over
static void qor_barriers(VkCommandBuffer cb, uint32_t n, const VkImageMemoryBarrier *b)
{
	if (!atomic_load_explicit(&qor.n, memory_order_relaxed))
		return;
	for (uint32_t k = 0; k < n; k++) {
		if (b[k].dstQueueFamilyIndex != VK_QUEUE_FAMILY_EXTERNAL)
			continue;
		pthread_mutex_lock(&qor.lock);
		for (int i = 0; i < Q1_APP_TEXTURES; i++)
			if (qor.tex[i].id && qor.tex[i].img == b[k].image)
				qor_writes(cb, 1ull << i);
		pthread_mutex_unlock(&qor.lock);
	}
}

//! vkCreateImageView
static void qor_note_view(VkImageView view, VkImage img)
{
	if (!atomic_load(&qor.n))
		return;
	pthread_mutex_lock(&qor.lock);
	for (int i = 0; i < 128; i++)
		if (qor.view[i].view == view)
			qor.view[i].view = VK_NULL_HANDLE; // (a handle used again)
	for (int i = 0; i < Q1_APP_TEXTURES; i++)
		if (qor.tex[i].id && qor.tex[i].img == img) {
			const unsigned k = qor.next_view++ % 128;
			qor.view[k].view = view;
			qor.view[k].tex = i;
		}
	pthread_mutex_unlock(&qor.lock);
}

static VKAPI_ATTR VkResult VKAPI_CALL qor_CreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo *ci, const VkAllocationCallbacks *alloc,
                                                            VkFramebuffer *out)
{
	const VkResult r = ((PFN_vkCreateFramebuffer)device_of(device)->gdpa(device, "vkCreateFramebuffer"))(device, ci, alloc, out);
	if (r != VK_SUCCESS || !atomic_load(&qor.n) || ci->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT)
		return r;
	uint64_t mask = 0;
	pthread_mutex_lock(&qor.lock);
	for (uint32_t k = 0; k < ci->attachmentCount; k++)
		for (int i = 0; i < 128; i++)
			if (qor.view[i].view && qor.view[i].view == ci->pAttachments[k])
				mask |= 1ull << qor.view[i].tex;
	for (int i = 0; i < 128; i++)
		if (qor.fb[i].fb == *out)
			qor.fb[i].fb = VK_NULL_HANDLE;
	if (mask) {
		const unsigned k = qor.next_fb++ % 128;
		qor.fb[k].fb = *out;
		qor.fb[k].mask = mask;
	}
	pthread_mutex_unlock(&qor.lock);
	return r;
}

static void qor_begins(VkCommandBuffer cb, VkFramebuffer fb)
{
	if (!atomic_load_explicit(&qor.n, memory_order_relaxed))
		return;
	pthread_mutex_lock(&qor.lock);
	for (int i = 0; i < 128; i++)
		if (qor.fb[i].fb == fb) {
			qor_writes(cb, qor.fb[i].mask);
			break;
		}
	pthread_mutex_unlock(&qor.lock);
}

static VKAPI_ATTR void VKAPI_CALL qor_CmdBeginRenderPass(VkCommandBuffer cb, const VkRenderPassBeginInfo *bi, VkSubpassContents c)
{
	static PFN_vkCmdBeginRenderPass next;
	if (!next)
		next = (PFN_vkCmdBeginRenderPass)device_of(cb)->gdpa(device_of(cb)->handle, "vkCmdBeginRenderPass");
	qor_begins(cb, bi->framebuffer);
	next(cb, bi, c);
}

//! A copy into this image, by whichever command
static void qor_copied(VkCommandBuffer cb, VkImage img)
{
	if (!atomic_load_explicit(&qor.n, memory_order_relaxed))
		return;
	pthread_mutex_lock(&qor.lock);
	for (int i = 0; i < Q1_APP_TEXTURES; i++)
		if (qor.tex[i].id && qor.tex[i].img == img)
			qor_writes(cb, 1ull << i);
	pthread_mutex_unlock(&qor.lock);
}

#define NEXT(n)                                                                                                        \
	static PFN_vk##n next;                                                                                         \
	if (!next)                                                                                                     \
		next = (PFN_vk##n)device_of(cb)->gdpa(device_of(cb)->handle, "vk" #n);
static VKAPI_ATTR void VKAPI_CALL qor_CmdCopyImage(VkCommandBuffer cb, VkImage from, VkImageLayout fl, VkImage to, VkImageLayout tl, uint32_t n,
                                                   const VkImageCopy *r)
{
	NEXT(CmdCopyImage)
	qor_copied(cb, to);
	next(cb, from, fl, to, tl, n, r);
}

static VKAPI_ATTR void VKAPI_CALL qor_CmdBlitImage(VkCommandBuffer cb, VkImage from, VkImageLayout fl, VkImage to, VkImageLayout tl, uint32_t n,
                                                   const VkImageBlit *r, VkFilter filter)
{
	NEXT(CmdBlitImage)
	qor_copied(cb, to);
	next(cb, from, fl, to, tl, n, r, filter);
}

static VKAPI_ATTR void VKAPI_CALL qor_CmdResolveImage(VkCommandBuffer cb, VkImage from, VkImageLayout fl, VkImage to, VkImageLayout tl,
                                                      uint32_t n, const VkImageResolve *r)
{
	NEXT(CmdResolveImage)
	qor_copied(cb, to);
	next(cb, from, fl, to, tl, n, r);
}
#undef NEXT

static PFN_vkVoidFunction qor_proc(const char *name)
{
	if (strcmp(name, "vkCmdCopyImage") == 0)
		return (PFN_vkVoidFunction)qor_CmdCopyImage;
	if (strcmp(name, "vkCmdBlitImage") == 0)
		return (PFN_vkVoidFunction)qor_CmdBlitImage;
	if (strcmp(name, "vkCmdResolveImage") == 0)
		return (PFN_vkVoidFunction)qor_CmdResolveImage;
	if (strcmp(name, "vkCreateFramebuffer") == 0)
		return (PFN_vkVoidFunction)qor_CreateFramebuffer;
	if (strcmp(name, "vkCmdBeginRenderPass") == 0)
		return (PFN_vkVoidFunction)qor_CmdBeginRenderPass;
	return NULL;
}

//! These command buffers are about to be submitted
static void qor_cmds(uint32_t n, const VkCommandBuffer *cmds)
{
	if (!atomic_load(&qor.n))
		return;
	pthread_mutex_lock(&qor.lock);
	for (uint32_t k = 0; k < n; k++)
		for (int c = 0; c < 16; c++)
			if (qor.cb[c].cb == cmds[k]) {
				qor.pending |= qor.cb[c].mask;
				qor.cb[c].cb = VK_NULL_HANDLE;
			}
	pthread_mutex_unlock(&qor.lock);
}

//! Picture `count` is about to be submitted. It holds nothing but the hand-over: what draws the texture was submitted right before it, by itself, and is
//! finished before it, on the same queue. page: where vrcompositor reads, NULL: not known yet. again: only tells the page what is known.
static void qor_picture(struct q1_app_page *page, uint64_t count, bool again)
{
	if (!atomic_load(&qor.n))
		return;
	pthread_mutex_lock(&qor.lock);
	for (int i = 0; i < Q1_APP_TEXTURES; i++) {
		if (!again && qor.tex[i].id && qor.pending & 1ull << i)
			qor.tex[i].wrote = count;
		if (!page)
			continue;
		struct q1_app_tex *t = &page->tex[i];
		if (t->id != qor.tex[i].id) { // (a reader that finds the id has the rest)
			__atomic_store_n(&t->id, 0, __ATOMIC_SEQ_CST);
			t->fd = qor.tex[i].fd;
		}
		__atomic_store_n(&t->wrote, qor.tex[i].id ? qor.tex[i].wrote : 0, __ATOMIC_SEQ_CST);
		__atomic_store_n(&t->id, qor.tex[i].id, __ATOMIC_SEQ_CST);
	}
	if (!again)
		qor.pending = 0;
	pthread_mutex_unlock(&qor.lock);
}
