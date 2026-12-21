// quest1_sameupdate: vrcompositor's buffer updates that change nothing, left out (included by quest1_scanout_passes.c,
// vrcompositor only).
//
// 2026-12-21, dashboard shown: at the start of every frame vrcompositor (2.19.3) writes the geometry of its overlay
// quads again, ~40 vertex buffers of 800 bytes and ~40 index buffers of 120, with the bytes they already hold (22356 of
// 22392 updates in 10 s). Each vkCmdUpdateBuffer stands between two barriers (the fragments drawn before it, then the
// vertex fetch after it), so the GPU was drained ~160 times a frame before its first draw. Per-pass timestamps do not
// show it: they start at the first render pass.
//
// The layer keeps a copy of what each vertex or index buffer was last given and leaves an update out when the buffer
// already holds it (quest1_sameupdate.h says when that is sure), with the two barriers around it:
//  - a barrier on one such buffer alone is held back until the next command. If that is an update left out, it goes too;
//    anything else records it first (su_flush, from rm_flush and the commands below);
//  - the barrier on the same buffer right after an update left out had nothing to wait for.
// Only buffers made for vertices, indices and transfers are followed (no shader can write them), and not while their
// memory is mapped.

#include "quest1_sameupdate.h"

#define SU_CBS 32

static struct su su_state;
static pthread_mutex_t su_lock = PTHREAD_MUTEX_INITIALIZER;
static _Atomic unsigned su_stat_same, su_stat_other;

struct su_cb
{
	VkCommandBuffer cb;
	uint64_t skipped; //!< the buffer whose update was just left out
	bool held;
	VkPipelineStageFlags src, dst;
	VkDependencyFlags dep;
	VkBufferMemoryBarrier b;
};
static struct su_cb su_cbs[SU_CBS];

static bool u32_buf_mapped(VkBuffer b); // quest1_compat_cmdbuf.c

//! Under su_lock: cb's state (add: a free one). NULL with more command buffers than followed: nothing is held for it.
static struct su_cb *su_cb_get(VkCommandBuffer cb, bool add)
{
	struct su_cb *f = NULL;
	for (unsigned i = 0; i < SU_CBS; i++) {
		if (su_cbs[i].cb == cb)
			return &su_cbs[i];
		if (!su_cbs[i].cb && !f)
			f = &su_cbs[i];
	}
	if (add && f) {
		memset(f, 0, sizeof(*f));
		f->cb = cb;
	}
	return add ? f : NULL;
}

static void su_note_buffer(VkBuffer b, const VkBufferCreateInfo *ci)
{
	const VkBufferUsageFlags geometry = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
	const VkBufferUsageFlags ok = geometry | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	if (!rm_active())
		return;
	pthread_mutex_lock(&su_lock);
	if ((ci->usage & geometry) && !(ci->usage & ~ok) && !ci->pNext && ci->sharingMode == VK_SHARING_MODE_EXCLUSIVE)
		su_track(&su_state, (uint64_t)b);
	else
		su_forget(&su_state, (uint64_t)b); // a handle used again
	pthread_mutex_unlock(&su_lock);
}

static void su_forget_buffer(VkBuffer b)
{
	if (!rm_active() || !b)
		return;
	pthread_mutex_lock(&su_lock);
	su_forget(&su_state, (uint64_t)b);
	pthread_mutex_unlock(&su_lock);
}

//! A write into b whose data the layer does not see.
static void su_buf_unknown(VkCommandBuffer cb, VkBuffer b)
{
	if (!rm_active())
		return;
	pthread_mutex_lock(&su_lock);
	su_unknown(&su_state, (uint64_t)cb, (uint64_t)b);
	pthread_mutex_unlock(&su_lock);
}

//! vkBeginCommandBuffer, or the command buffer is freed.
static void su_cb_begin(VkCommandBuffer cb)
{
	if (!rm_active())
		return;
	pthread_mutex_lock(&su_lock);
	su_begun(&su_state, (uint64_t)cb);
	struct su_cb *c = su_cb_get(cb, false);
	if (c)
		memset(c, 0, sizeof(*c));
	pthread_mutex_unlock(&su_lock);
}

//! vkQueueSubmit.
static void su_submit(uint32_t n, const VkSubmitInfo *submits)
{
	if (!rm_active())
		return;
	pthread_mutex_lock(&su_lock);
	for (uint32_t s = 0; s < n; s++)
		for (uint32_t k = 0; k < submits[s].commandBufferCount; k++)
			su_submitted(&su_state, (uint64_t)submits[s].pCommandBuffers[k]);
	pthread_mutex_unlock(&su_lock);
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdPipelineBarrier(VkCommandBuffer cb, VkPipelineStageFlags src, VkPipelineStageFlags dst,
                                                       VkDependencyFlags dep, uint32_t nm, const VkMemoryBarrier *m,
                                                       uint32_t nb, const VkBufferMemoryBarrier *b, uint32_t ni,
                                                       const VkImageMemoryBarrier *im);

//! Before any command but the ones below: a barrier held back is recorded.
static void su_flush(VkCommandBuffer cb)
{
	if (!rm_active())
		return;
	struct su_cb h = {0};
	pthread_mutex_lock(&su_lock);
	struct su_cb *c = su_cb_get(cb, false);
	if (c) {
		h = *c;
		c->held = false;
		c->skipped = 0;
	}
	pthread_mutex_unlock(&su_lock);
	if (h.held)
		qs_CmdPipelineBarrier(cb, h.src, h.dst, h.dep, 0, NULL, 1, &h.b, 0, NULL);
}

//! vkCmdPipelineBarrier: true when held back, or left out with the update before it.
static bool su_barrier(VkCommandBuffer cb, VkPipelineStageFlags src, VkPipelineStageFlags dst, VkDependencyFlags dep,
                       uint32_t nm, uint32_t nb, const VkBufferMemoryBarrier *b, uint32_t ni)
{
	if (!rm_active())
		return false;
	const bool one = nm == 0 && ni == 0 && nb == 1 && !b[0].pNext && b[0].srcQueueFamilyIndex == b[0].dstQueueFamilyIndex;
	bool out = false;
	pthread_mutex_lock(&su_lock);
	struct su_cb *c = su_cb_get(cb, false);
	if (one && c && c->skipped && c->skipped == (uint64_t)b[0].buffer && src == VK_PIPELINE_STAGE_TRANSFER_BIT) {
		c->skipped = 0;
		out = true;
	}
	const struct su_buf *e = one && !out ? su_find(&su_state, (uint64_t)b[0].buffer) : NULL;
	pthread_mutex_unlock(&su_lock);
	if (out)
		return true;
	su_flush(cb);
	if (!e || e->given_up)
		return false;
	pthread_mutex_lock(&su_lock);
	c = su_cb_get(cb, true);
	if (c) {
		c->held = true;
		c->src = src;
		c->dst = dst;
		c->dep = dep;
		c->b = b[0];
		out = true;
	}
	pthread_mutex_unlock(&su_lock);
	return out;
}

//! vkCmdUpdateBuffer: true when the buffer already holds the data (nothing recorded). Otherwise a barrier held back is
//! recorded, and the update must be.
static bool su_same(VkCommandBuffer cb, VkBuffer b, VkDeviceSize off, VkDeviceSize size, const void *data)
{
	if (!rm_active())
		return false;
	const bool mapped = u32_buf_mapped(b);
	bool same = false;
	pthread_mutex_lock(&su_lock);
	const bool followed = su_find(&su_state, (uint64_t)b) != NULL;
	if (followed && mapped)
		su_unknown(&su_state, (uint64_t)cb, (uint64_t)b);
	else if (followed)
		same = su_update(&su_state, (uint64_t)cb, (uint64_t)b, off, size, data);
	struct su_cb *c = same ? su_cb_get(cb, true) : NULL;
	bool other = false; // a barrier held for another buffer
	if (c) {
		other = c->held && c->b.buffer != b;
		if (!other)
			c->held = false;
	}
	pthread_mutex_unlock(&su_lock);
	if (followed)
		atomic_fetch_add(same ? &su_stat_same : &su_stat_other, 1);
	if (!same || other)
		su_flush(cb);
	if (c) {
		pthread_mutex_lock(&su_lock);
		c->skipped = (uint64_t)b;
		pthread_mutex_unlock(&su_lock);
	}
	return same;
}

//! Logged every 5 s with the render pass merge's.
static void su_stats(void)
{
	unsigned s = atomic_exchange(&su_stat_same, 0), o = atomic_exchange(&su_stat_other, 0);
	if (s + o)
		LOG("geometry updates: %u left out (the buffer already held them), %u recorded in 5 s\n", s, o);
}
