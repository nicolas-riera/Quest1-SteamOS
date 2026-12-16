// quest1_compose: Steam Link VR's picture composited by Monado instead of vrcompositor's distortion pass (2026-12-04).
// Part of quest1_modifier.c (included at its end: one translation unit with quest1_compat.c).
//
// While vrlink streams, vrcompositor drew its frames in its distortion pass only: the eyes' passes rendered the system
// layer (the headset's overlays: dashboard, pointer, room view) into its own images, and the distortion pass laid them
// over the layer's copy of the picture into Monado's buffers (~4 ms of GPU a frame with the dashboard: 5 Mpx written
// with a heavy shader, then read again by Monado's warp). Now, as in scene mode without a stream, the eyes render
// straight into Monado's buffers (quest1_scanout_cmds.c: redirected), the distortion pass is dropped, and the copy of
// the picture goes into a buffer of its own that Monado reads (Q1D_BUFFER, half Q1D_STREAM_HALF). With each frame the
// layer sends what the distortion pass would have done with it (Q1D_FRAME's stream): vrcompositor's re-projection of
// the picture into the frame (its uniforms, read here on the CPU), the view's place in the atlas, the sharp insets, the
// PC's chroma key, the colour scales. Monado's warp then puts the picture under the frame in the pass it runs anyway,
// per colour channel (the lens' chromatic aberration), as the distortion shader composited them
// (distort_layered_identity.frag; Monado's quest1_compose_spv.h): the picture is resampled once instead of twice.
//
// What the distortion pass read (vrcompositor 2.19.3, distort_vs_reproject_layered + distort_ps_layered, read with a
// test build on 2026-12-04): binding 0/4 the frame's uniforms (vkCmdUpdateBuffer: the layer's CPU copy, rm_buf), 2/6
// the layers' (2800 bytes of host memory: quest1_modifier_pose.c's snapshot, settled to the picture's pose at the
// submit), 3 the eye's projection and pose (a device buffer filled each frame with vkCmdCopyBuffer from host memory
// vrcompositor writes: mapped here, read at the submit). Per vertex: the frame's NDC (x, y, z0, 1), times M4 (the
// eye's inverse projection) and M0 (its pose; M1, the pose at the end of scan-out, is the same here), then the
// picture's eye's inverse pose and projection, gives the picture's clip coordinates; their (0.5 + 0.5 x / w,
// 0.5 - 0.5 y / w) between the view's corners in the atlas is where the picture is read. With z0 fixed, that is a 3x3
// projective map of the frame's NDC, which Monado applies per vertex of its own mesh.
//
// Frames with no eye pass (the dashboard closed and no overlay: a game) are composited too: their distortion pass drew
// the picture alone into Monado's buffer, ~4 ms of vrcompositor's GPU a frame for a copy that Monado's warp then read
// again. vrcompositor's barrier before it reads the picture decides (qmc_noeye: no eye pass came before it in the
// command buffer), the copy goes into a stream buffer, the distortion pass is dropped, and the frame is sent `empty`:
// Monado's warp reads the picture alone, the frame's buffer not at all (the sampler's opaque black border at its edge
// computed instead, as a bilinear tap of an empty buffer would give it).
//
// Not composited (the distortion pass runs as before): SteamVR's other versions, the copies' other paths
// (enableSimplifiedShaders), no Monado. Remote Play's spectator is composited too since 2026-12-16: Monado's copy of
// the frame for it puts the picture under the frame the same way (comp_window_mdp_spect.c). (The A/B switch of the
// work, "nocompose" in /tmp/quest1-layer, went before the branch was merged.)

#include "quest1_keep_view.h"

static _Atomic int qmc_219; //!< vrcompositor's distortion shader is 2.19.3's (quest1_compat_modules.c)
static bool qd_is_distortion(VkPipeline p); // quest1_compat_pipelines.c

struct qmc_buf
{
	AHardwareBuffer *ahb;
	VkImage img;
	VkDeviceMemory mem;
	VkImageView view;
	VkFramebuffer fb;
	int fd;
	uint32_t stride_px;
	bool ubwc;
};

//! The frame's uniforms as the skipped distortion draw of one half would have read them.
struct qmc_half_cap
{
	bool have;
	float frame[76];      //!< binding 4 (and 0): the frame's (2.19 layout, quest1's distort_layered_identity.frag)
	VkDeviceSize layers;  //!< binding 2: where in the stream pose's host memory
	uint64_t b3mem;       //!< binding 3: the host memory its copy came from, and where
	VkDeviceSize b3off;
};

static struct
{
	pthread_mutex_t lock;
	struct qmc_buf b[Q1D_STREAM_BUFS];
	unsigned n;
	bool failed;
	uint64_t failed_ns; //!< when it failed: tried again QMC_IDLE_NS later
	uint32_t w, h;              //!< the buffers' size
	struct qmc_pack pk;         //!< the frame's rows in them (quest1_modifier_record.c)
	int latest;                 //!< the buffer of the last picture copied for a composited frame, -1
	int img_buf[QD_MAX_IMAGES]; //!< the buffer each swapchain image's frame shows, -1
	unsigned sent;              //!< buffers handed to Monado on socket sent_sock - 1
	int sent_sock;
	struct q1d_stream params[QD_MAX_IMAGES]; //!< per image, its frame's (buf -1: none)
	struct
	{
		VkCommandBuffer cb;
		int idx, buf;
		bool empty; //!< no eye pass: nothing in the frame's buffer
		struct qmc_half_cap half[2];
	} cap[16];
	struct
	{
		VkBuffer dst;
		uint64_t smem;
		VkDeviceSize soff, doff, size;
	} copy[16]; //!< the last small copies into buffers (binding 3's source)
	unsigned ncopy;
	struct
	{
		uint64_t mem;
		const uint8_t *p;
	} map[8];
	float last_frame[2][76]; //!< the last frame uniforms seen, for a draw whose copy is not known
	bool have_last[2];
	unsigned frames, nopic, noview, made_log;
	struct qkv kv; //!< the last view of each half, for the frames that have none (qmc_keep_view)
	uint64_t log_ns;
	uint64_t want_ns; //!< when a frame was last composited (qmc_want), for qmc_release_locked
} qmc = {PTHREAD_MUTEX_INITIALIZER, .latest = -1, .img_buf = {-1, -1, -1, -1}};

//! Call with qmc.lock held: a buffer that no frame shows and no new copy goes into, -1 if none.
static int qmc_free_locked(void)
{
	for (unsigned s = 0; s < qmc.n; s++) {
		bool used = (int)s == qmc.latest;
		for (unsigned i = 0; i < QD_MAX_IMAGES && !used; i++)
			used = qmc.img_buf[i] == (int)s;
		if (!used)
			return (int)s;
	}
	return -1;
}

//! A new connection to Monado (sc->mutex held, as qs_mon_present takes them): the buffers go to it again.
static void qmc_mon_connected(void)
{
	pthread_mutex_lock(&qmc.lock);
	qmc.sent_sock = 0;
	qmc.sent = 0;
	pthread_mutex_unlock(&qmc.lock);
}

//! A buffer's objects destroyed, whichever were made.
static void qmc_buf_free(struct device *d, VkDevice device, struct qmc_buf *b)
{
	if (b->fb)
		((PFN_vkDestroyFramebuffer)d->gdpa(device, "vkDestroyFramebuffer"))(device, b->fb, NULL);
	if (b->view)
		((PFN_vkDestroyImageView)d->gdpa(device, "vkDestroyImageView"))(device, b->view, NULL);
	if (b->img)
		((PFN_vkDestroyImage)d->gdpa(device, "vkDestroyImage"))(device, b->img, NULL);
	if (b->mem)
		((PFN_vkFreeMemory)d->gdpa(device, "vkFreeMemory"))(device, b->mem, NULL);
	if (b->ahb)
		qs_ahb.release(b->ahb);
	memset(b, 0, sizeof(*b));
	b->fd = -1;
}

//! One more buffer of w x h (render thread). Call with qmc.lock held.
static bool qmc_make_locked(struct qd_swapchain *sc, uint32_t w, uint32_t h)
{
	if (qmc.n >= Q1D_STREAM_BUFS || !qcs.rp)
		return false;
	struct device *d = sc->d;
	VkDevice device = sc->device;
	VkExternalMemoryImageCreateInfo emi = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
	emi.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
	VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &emi};
	ici.imageType = VK_IMAGE_TYPE_2D;
	ici.format = VK_FORMAT_R8G8B8A8_UNORM;
	ici.extent = (VkExtent3D){w, h, 1};
	ici.mipLevels = 1;
	ici.arrayLayers = 1;
	ici.samples = VK_SAMPLE_COUNT_1_BIT;
	ici.tiling = VK_IMAGE_TILING_OPTIMAL;
	ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	struct qmc_buf *b = &qmc.b[qmc.n];
	memset(b, 0, sizeof(*b));
	b->fd = -1;
	VkResult r = qs_import(sc, &ici, &b->ahb, &b->img, &b->mem, &b->fd, &b->stride_px, &b->ubwc);
	VkImageViewCreateInfo vc = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, b->img, VK_IMAGE_VIEW_TYPE_2D,
	                            VK_FORMAT_R8G8B8A8_UNORM, {0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	if (r == VK_SUCCESS)
		r = d->CreateImageView(device, &vc, NULL, &b->view);
	VkFramebufferCreateInfo fc = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, qcs.rp, 1, &b->view, w, h, 1};
	if (r == VK_SUCCESS)
		r = ((PFN_vkCreateFramebuffer)d->gdpa(device, "vkCreateFramebuffer"))(device, &fc, NULL, &b->fb);
	LOG("stream: composited by Monado: buffer %u for its pictures, %ux%u (%s): %d\n", qmc.n, w, h,
	    b->ubwc ? "UBWC" : "linear", r);
	if (r != VK_SUCCESS) {
		// what was made goes now (until 2026-12-12 it stayed: a 16 MB gralloc buffer and its image lost at each such
		// failure); no buffer is made again for QMC_IDLE_NS (the frames go the old way meanwhile)
		qmc_buf_free(d, device, b);
		qmc.failed = true;
		qmc.failed_ns = now_ns();
		return false;
	}
	qmc.w = w;
	qmc.h = h;
	qmc.n++;
	return true;
}

//! No frame composited for QMC_IDLE_NS: the buffers go, here and in Monado (Q1D_BUFFER of width 0), made again when a
//! frame is (since the frames with no eye pass are composited too, that is when the stream stops). Up to four: with
//! the GPU late, Monado holds three frames (one shown, one pending, one queued) while the next copy goes into a fourth;
//! a test build capped at three refused a buffer ~3 times a second even with each freed at Monado's Q1D_RELEASE
//! (2026-12-04), and a refused frame goes the old way (~3 ms more of vrcompositor's GPU). Call with sc->mutex and
//! qmc.lock held, from qs_mon_present: no frame being recorded holds one then (qmc_want comes first in a frame, on the
//! same thread), and the last copy into them is long done.
#define QMC_IDLE_NS 10000000000ull
static void qmc_release_locked(struct qd_swapchain *sc)
{
	struct device *d = sc->d;
	VkDevice device = sc->device;
	for (unsigned s = 0; s < qmc.n; s++) {
		struct qmc_buf *b = &qmc.b[s];
		if (qmc.sent_sock == sc->mon_sock + 1 && s < qmc.sent) {
			struct q1d_msg m;
			memset(&m, 0, sizeof(m));
			m.type = Q1D_BUFFER;
			m.index = s;
			m.half = Q1D_STREAM_HALF;
			m.stream.buf = -1;
			send(sc->mon_sock, &m, sizeof(m), MSG_NOSIGNAL);
		}
		qmc_buf_free(d, device, b);
	}
	LOG("stream: composited by Monado: nothing composited for %llu s: its %u buffers freed\n",
	    QMC_IDLE_NS / 1000000000ull, qmc.n);
	qmc.n = 0;
	qmc.sent = 0;
	qmc.latest = -1;
	qmc.failed = false; // (another size can be made then)
	for (unsigned i = 0; i < QD_MAX_IMAGES; i++)
		qmc.img_buf[i] = -1;
}

//! At an eye's first pass with a stream running (render thread): whether this frame is composited by Monado. A buffer
//! for its copy must be free now (made if needed): the copy comes later in the frame, when the eyes' passes can no
//! longer go back to vrcompositor's images.
static bool qmc_want(struct qd_swapchain *sc)
{
	// Remote Play's spectator no longer turns it off (2026-12-16, issue #101): Monado's copy for it composites the
	// picture too (comp_window_mdp_spect.c), where vrcompositor's distortion pass cost the headset ~2 fps and showed
	// the spectator black frames as the dashboard opened or closed.
	if (!sc || !atomic_load(&qmc_219) || !qcp_inset_in_distortion() || qcp_srgb_out())
		return false;
	pthread_mutex_lock(&sc->mutex);
	bool monado = sc->mon_sock >= 0;
	pthread_mutex_unlock(&sc->mutex);
	const uint32_t w = atomic_load(&qcp_frame_w), h = atomic_load(&qcp_frame_h);
	if (!monado || !w || !h)
		return false; // (until the first copy, the old way: its size is then known)
	// the rows the copy will write (qcp_record), packed in the buffers (qmc_pack_make): with the views of vrlink's
	// newest submit, the picture this frame will most likely copy (its own views are known only at the copy)
	struct q1_views v;
	int32_t tile[2][4];
	float tview[2][4];
	const bool tiles = qcs.pipe3 && qcp_views_live(&v) && qcp_tiles(&v, w, h, tile, tview);
	pthread_mutex_lock(&qmc.lock);
	const bool fits = !qmc.n || qmc_pack_fits(&qmc.pk, w, h, tiles, tile, tview);
	if (qmc.failed && !qmc.n && now_ns() - qmc.failed_ns > QMC_IDLE_NS)
		qmc.failed = false; // (with buffers made, qmc_release_locked clears it once they go)
	bool ok = !qmc.failed && fits;
	if (ok && qmc_free_locked() < 0) {
		if (!qmc.n)
			qmc_pack_make(&qmc.pk, w, h, tiles, tile, tview);
		ok = qmc_make_locked(sc, w, qmc.pk.h);
	}
	if (ok)
		qmc.want_ns = now_ns();
	const uint32_t bh = qmc.h;
	pthread_mutex_unlock(&qmc.lock);
	if (!fits) {
		static int logged;
		if (logged++ < 4)
			LOG("stream: the picture's size or insets changed (%ux%u, buffers %ux%u): composited by vrcompositor until "
			    "they go\n", w, h, qmc.w, bh);
	}
	return ok;
}

//! vkCmdPipelineBarrier before vrcompositor reads the picture (render thread): in a frame with no eye pass so far, the
//! frame is composited by Monado over an empty buffer when it can be. Eye passes come before this barrier in a frame
//! (rptrace, 2026-12-04: with the dashboard, its passes, then the barrier, then the distortion pass; without, the
//! barrier, then the distortion pass, in the same command buffer).
static void qmc_noeye(VkCommandBuffer cb)
{
	if (!qs_scene_w)
		return;
	pthread_mutex_lock(&qs_cbst_lock);
	typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	const bool fresh = !e || (e->runs == 0 && !e->compose);
	pthread_mutex_unlock(&qs_cbst_lock);
	if (!fresh)
		return;
	pthread_mutex_lock(&qs_twin_lock);
	struct qd_swapchain *sc = qs_direct_scs[0];
	pthread_mutex_unlock(&qs_twin_lock);
	if (!qmc_want(sc))
		return;
	pthread_mutex_lock(&qs_cbst_lock);
	e = qs_cbst_get(cb, true);
	if (e->runs == 0) {
		e->compose = true;
		e->noeye = true;
	}
	pthread_mutex_unlock(&qs_cbst_lock);
}

//! qs_reserve: swapchain image idx gets a new frame (its last one is no longer shown nor read).
static void qmc_reserved(int idx)
{
	if (idx < 0 || idx >= QD_MAX_IMAGES)
		return;
	pthread_mutex_lock(&qmc.lock);
	qmc.img_buf[idx] = -1;
	qmc.params[idx].buf = -1;
	pthread_mutex_unlock(&qmc.lock);
}

//! Whether command buffer cb records a composited frame.
static bool qmc_composes(VkCommandBuffer cb)
{
	pthread_mutex_lock(&qs_cbst_lock);
	typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	bool r = e && e->compose;
	pthread_mutex_unlock(&qs_cbst_lock);
	return r;
}

//! qcp_record, a composited frame's new picture: the buffer it is copied into (its framebuffer for the copy pass), -1
//! if none (cannot happen: qmc_want kept one free).
static int qmc_take(VkFramebuffer *fb)
{
	pthread_mutex_lock(&qmc.lock);
	int s = qmc_free_locked();
	if (s >= 0)
		*fb = qmc.b[s].fb;
	pthread_mutex_unlock(&qmc.lock);
	return s;
}

//! The pack of stream buffer s (qcp_record), false if there is no such buffer.
static bool qmc_pack_get(int s, struct qmc_pack *out)
{
	pthread_mutex_lock(&qmc.lock);
	const bool ok = s >= 0 && (unsigned)s < qmc.n;
	if (ok)
		*out = qmc.pk;
	pthread_mutex_unlock(&qmc.lock);
	return ok;
}

//! The copy of the frame's picture into buffer s is recorded: frames from now on show it.
static void qmc_copied(int s)
{
	pthread_mutex_lock(&qmc.lock);
	qmc.latest = s;
	pthread_mutex_unlock(&qmc.lock);
}

//! The picture in buffer `latest` is the one vrcompositor shows (no new copy needed), -1 if none.
static int qmc_latest(void)
{
	pthread_mutex_lock(&qmc.lock);
	int s = qmc.latest;
	pthread_mutex_unlock(&qmc.lock);
	return s;
}

//! vkBeginCommandBuffer: its captures go.
static void qmc_cb_begin(VkCommandBuffer cb)
{
	pthread_mutex_lock(&qmc.lock);
	for (unsigned i = 0; i < 16; i++)
		if (qmc.cap[i].cb == cb)
			qmc.cap[i].cb = VK_NULL_HANDLE;
	pthread_mutex_unlock(&qmc.lock);
}

//! vkCmdCopyBuffer: small copies are noted (binding 3 of the distortion pass is filled that way each frame).
static void qmc_note_copy(VkBuffer src, VkBuffer dst, uint32_t n, const VkBufferCopy *r)
{
	if (n != 1 || r[0].size > 1024 || !atomic_load(&qmc_219))
		return;
	uint64_t m = 0, o = 0;
	if (!u32_buf_mem(src, &m, &o))
		return;
	pthread_mutex_lock(&qmc.lock);
	unsigned k = 0;
	while (k < qmc.ncopy && qmc.copy[k].dst != dst)
		k++;
	if (k == qmc.ncopy)
		k = qmc.ncopy < 16 ? qmc.ncopy++ : 15;
	qmc.copy[k].dst = dst;
	qmc.copy[k].smem = m;
	qmc.copy[k].soff = o + r[0].srcOffset;
	qmc.copy[k].doff = r[0].dstOffset;
	qmc.copy[k].size = r[0].size;
	pthread_mutex_unlock(&qmc.lock);
}

//! Call with qmc.lock held: the layer's mapping of host memory m (mapped at its first use), NULL if it cannot be.
static const uint8_t *qmc_map_locked(struct device *d, VkDevice device, uint64_t m)
{
	for (unsigned k = 0; k < 8; k++)
		if (qmc.map[k].mem == m)
			return qmc.map[k].p;
	for (unsigned k = 0; k < 8; k++)
		if (!qmc.map[k].mem) {
			void *p = NULL;
			if (d->MapMemory(device, (VkDeviceMemory)m, 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS)
				p = NULL;
			qmc.map[k].mem = m;
			qmc.map[k].p = p;
			LOG("stream: composited by Monado: the eye's re-projection read from memory %llx: %s\n",
			    (unsigned long long)m, p ? "mapped" : "cannot be mapped");
			return p;
		}
	return NULL;
}

//! vkFreeMemory: its mapping goes.
static void qmc_free_memory(VkDeviceMemory m)
{
	pthread_mutex_lock(&qmc.lock);
	for (unsigned k = 0; k < 8; k++)
		if (qmc.map[k].mem == (uint64_t)m)
			qmc.map[k].mem = 0, qmc.map[k].p = NULL;
	pthread_mutex_unlock(&qmc.lock);
}

//! A draw of a composited frame's dropped distortion pass (half `half` of the display image): what its bindings hold,
//! for qmc_submit. Also ties the frame's image to the picture it shows.
static void qmc_capture(VkCommandBuffer cb)
{
	pthread_mutex_lock(&qs_cbst_lock);
	typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	// empty: no eye pass, or both cleared their buffer and drew nothing into it. The head-locked overlays are apart:
	// Remote Play's watching icon alone does not count (2026-12-16: it made every frame of a spectator session a full
	// one, 1.5 ms more of Monado's warp with the dashboard closed).
	bool comp = e && e->compose, empty = e && (e->noeye || (e->runs >= 2 && !e->drawn));
	int half = e ? e->dist_half : -1, idx = e ? e->idx : -1;
	VkPipeline pipe = e ? (VkPipeline)e->pipe : VK_NULL_HANDLE;
	pthread_mutex_unlock(&qs_cbst_lock);
	if (!comp || half < 0 || half > 1 || idx < 0 || idx >= QD_MAX_IMAGES || !qd_is_distortion(pipe))
		return;
	struct rm_cb *c = rm_get(cb);
	if (!c)
		return;
	struct rm_set set;
	bool known = false;
	pthread_mutex_lock(&rm_lock);
	const struct rm_set *pe = rm_set_find(c->slot[0].orig, false);
	if (pe && !pe->bad) {
		set = *pe;
		known = true;
	}
	pthread_mutex_unlock(&rm_lock);
	if (!known)
		return;
	struct qmc_half_cap h = {0};
	bool frame = false, layers = false, b3 = false;
	VkDeviceMemory hm = VK_NULL_HANDLE;
	const uint8_t *hmap = NULL;
	qsp_host(&hm, &hmap);
	for (uint32_t k = 0; k < set.nbuf; k++) {
		uint64_t m = 0, o = 0;
		u32_buf_mem(set.buf[k].b, &m, &o);
		if (set.buf[k].binding == 4) {
			pthread_mutex_lock(&rm_lock);
			const struct rm_buf *r = rm_buf_find(set.buf[k].b);
			frame = r && rm_buf_valid(r, set.buf[k].off, sizeof(h.frame));
			if (frame)
				memcpy(h.frame, r->shadow + set.buf[k].off, sizeof(h.frame));
			pthread_mutex_unlock(&rm_lock);
		} else if (set.buf[k].binding == 2 && hm && m == (uint64_t)hm) {
			h.layers = o + set.buf[k].off;
			layers = true;
		} else if (set.buf[k].binding == 3) {
			pthread_mutex_lock(&qmc.lock);
			for (unsigned i = 0; i < qmc.ncopy && !b3; i++)
				if (qmc.copy[i].dst == set.buf[k].b && set.buf[k].off >= qmc.copy[i].doff &&
				    set.buf[k].off + 400 <= qmc.copy[i].doff + qmc.copy[i].size) {
					h.b3mem = qmc.copy[i].smem;
					h.b3off = qmc.copy[i].soff + set.buf[k].off - qmc.copy[i].doff;
					b3 = true;
				}
			pthread_mutex_unlock(&qmc.lock);
		}
	}
	pthread_mutex_lock(&qmc.lock);
	if (frame) {
		memcpy(qmc.last_frame[half], h.frame, sizeof(h.frame));
		qmc.have_last[half] = true;
	} else if (qmc.have_last[half]) { // (not seen so far: vrcompositor updates them each frame)
		memcpy(h.frame, qmc.last_frame[half], sizeof(h.frame));
		frame = true;
	}
	h.have = frame && layers && b3;
	unsigned i = 0;
	while (i < 16 && qmc.cap[i].cb && qmc.cap[i].cb != cb)
		i++;
	if (i == 16)
		i = 0;
	if (qmc.cap[i].cb != cb) {
		memset(&qmc.cap[i], 0, sizeof(qmc.cap[i]));
		qmc.cap[i].cb = cb;
	}
	qmc.cap[i].idx = idx;
	qmc.cap[i].buf = qmc.latest;
	qmc.cap[i].empty = empty;
	qmc.cap[i].half[half] = h;
	qmc.img_buf[idx] = qmc.latest;
	pthread_mutex_unlock(&qmc.lock);
	static int logged;
	if (!h.have && logged++ < 8)
		LOG("stream: composited by Monado: a distortion draw's uniforms not found (frame %d, layers %d, re-projection "
		    "%d)\n",
		    frame, layers, b3);
}

//! r = a * b, 4x4 as SPIR-V's row-major uniforms store them (element (row i, column j) at [4 i + j]; vectors are rows)
static void qmc_mul(const float *a, const float *b, float *r)
{
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++)
			r[4 * i + j] = a[4 * i] * b[j] + a[4 * i + 1] * b[4 + j] + a[4 * i + 2] * b[8 + j] + a[4 * i + 3] * b[12 + j];
}

//! One half's parameters from what its distortion draw would have read: F the frame's uniforms, L the layers' (2800
//! bytes), B the eye's (100 floats). Shader names: distort_vs_reproject_layered / distort_ps_layered of 2.19.3.
static bool qmc_half_params(const float *F, const uint8_t *L, const float *B, struct q1d_stream *st,
                            struct q1d_stream_half *out, const struct q1_views *views, bool have_views,
                            const int32_t tile[2][4], uint32_t fw, uint32_t fh, const struct qmc_pack *pk)
{
	const uint32_t *Fu = (const uint32_t *)(const void *)F, *Bu = (const uint32_t *)(const void *)B;
	uint32_t count, u2;
	memcpy(&count, L, 4);
	// the layer the picture is (the vertex shader's choice): layer[count]'s 3rd uint against the eye's 8th
	uint32_t layer = count;
	if (count < 3) {
		memcpy(&u2, L + 16 + count * 928 + 8, 4);
		if (u2 != Bu[97])
			layer = Bu[96];
	} else {
		layer = Bu[96];
	}
	if (layer > 2)
		layer = 2;
	const uint32_t eye = Fu[72] ? 1 : 0; // frame.eye: which of the layer's two eyes
	const size_t lb = 16 + (size_t)layer * 928, eb = lb + 32 + (size_t)eye * 448;
	float m0[16], m4[16], bd[16];
	memcpy(m0, L + eb, sizeof(m0));        // the picture's eye: projection
	memcpy(m4, L + eb + 256, sizeof(m4));  // its inverse pose
	memcpy(bd, L + eb + 384, sizeof(bd));  // its view in the atlas
	float t1[16], t2[16], A[16];
	qmc_mul(B + 64, B, t1); // the frame's NDC to the world: M4 (inverse projection), then M0 (pose)
	qmc_mul(t1, m4, t2);
	qmc_mul(t2, m0, A);
	const float z0 = Fu[74] ? 0.99999f : B[98];
	const int col[3] = {0, 1, 3};
	for (int c = 0; c < 3; c++) {
		out->h[c] = A[col[c]];
		out->h[3 + c] = A[4 + col[c]];
		out->h[6 + c] = z0 * A[8 + col[c]] + A[12 + col[c]];
	}
	// the bounds' column 1: min (x, y) and max (z, w); column 2's z, w: the half size (2.19)
	out->uv[0] = bd[1];
	out->uv[1] = bd[5];
	out->uv[2] = bd[9];
	out->uv[3] = bd[13];
	out->inside[0] = (bd[1] + bd[9]) * 0.5f;
	out->inside[1] = (bd[5] + bd[13]) * 0.5f;
	out->inside[2] = bd[10];
	out->inside[3] = bd[14];
	uint32_t key;
	memcpy(&key, L + lb + 12, 4);
	st->key = key >= 1 && key <= 6 ? key : 0;
	const float hi = F[41] > 0 ? F[41] : 0.85f, lo0 = 1.5f * F[40];
	st->key_hi = hi;
	st->key_lo = lo0 < hi - 0.1f ? lo0 : hi - 0.1f;
	st->key_min = F[43];
	memcpy(st->scale, F + 48, sizeof(st->scale));
	memcpy(st->post, F + 52, sizeof(st->post));
	st->floor_ = F[56];
	st->srgb = F[57] != 0.0f;
	// the inset over this eye's view (qd_push_insets: per half of the atlas, the top one for the view above 0.5)
	memset(out->place, 0, sizeof(out->place));
	memset(out->tile, 0, sizeof(out->tile));
	const int ah = out->inside[1] < 0.5f ? 0 : 1;
	for (int e = 0; have_views && e < 2; e++) {
		const float *w = views->wide[e];
		if (((w[1] + w[3]) * 0.5f < 0.5f ? 0 : 1) != ah)
			continue;
		memcpy(out->place, views->inset[e], sizeof(out->place));
		out->tile[0] = (float)tile[ah][0] / (float)fw;
		out->tile[1] = (float)tile[ah][1] / (float)fh;
		out->tile[2] = (float)(tile[ah][0] + tile[ah][2]) / (float)fw;
		out->tile[3] = (float)(tile[ah][1] + tile[ah][3]) / (float)fh;
	}
	// the buffer's rows are packed (qmc_pack_make): v from the frame's rows to the buffer's, the view's (and its
	// inset's place over it) with its own rows' offset, the tile with its own
	if (out->inside[2] <= 0.0f || out->inside[3] <= 0.0f)
		return true; // (no view: nothing of the picture shows, wherever)
	if (pk->fh != fh || !pk->h)
		return false;
	const float H = (float)pk->h, ffh = (float)fh;
	const int32_t dv = qmc_pack_dy(pk, (int32_t)(out->inside[1] * ffh));
	if (dv == INT32_MIN)
		return false;
	out->uv[1] = (out->uv[1] * ffh - (float)dv) / H;
	out->uv[3] = (out->uv[3] * ffh - (float)dv) / H;
	out->inside[1] = (out->inside[1] * ffh - (float)dv) / H;
	out->inside[3] = out->inside[3] * ffh / H;
	if (out->place[2] > out->place[0]) {
		out->place[1] = (out->place[1] * ffh - (float)dv) / H;
		out->place[3] = (out->place[3] * ffh - (float)dv) / H;
		const int32_t dt = qmc_pack_dy(pk, tile[ah][1]);
		if (dt == INT32_MIN)
			return false;
		out->tile[1] = (out->tile[1] * ffh - (float)dt) / H;
		out->tile[3] = (out->tile[3] * ffh - (float)dt) / H;
	}
	return true;
}

//! A half whose frame has no view of the picture keeps the last one seen (quest1_keep_view.h). True when it did.
static bool qmc_keep_view(int h, struct q1d_stream_half *half, uint32_t *key)
{
	const bool keyed = qcp_stream_keyed();
	pthread_mutex_lock(&qmc.lock);
	const bool kept = qkv_apply(&qmc.kv, h, half, key, keyed, now_ns());
	pthread_mutex_unlock(&qmc.lock);
	return kept;
}

//! vkQueueSubmit, after the stream pose's snapshots are settled (qsp_submit): the parameters of each composited frame
//! in these command buffers, for its Q1D_FRAME.
static void qmc_submit(uint32_t n, const VkSubmitInfo *submits)
{
	if (!atomic_load(&qmc_219))
		return;
	VkDeviceMemory hm = VK_NULL_HANDLE;
	const uint8_t *hmap = NULL;
	qsp_host(&hm, &hmap);
	for (uint32_t s = 0; s < n; s++)
		for (uint32_t k = 0; k < submits[s].commandBufferCount; k++) {
			VkCommandBuffer cb = submits[s].pCommandBuffers[k];
			pthread_mutex_lock(&qmc.lock);
			unsigned i = 0;
			while (i < 16 && qmc.cap[i].cb != cb)
				i++;
			if (i == 16) {
				pthread_mutex_unlock(&qmc.lock);
				continue;
			}
			typeof(qmc.cap[0]) cap = qmc.cap[i];
			qmc.cap[i].cb = VK_NULL_HANDLE;
			pthread_mutex_unlock(&qmc.lock);
			struct q1d_stream st;
			memset(&st, 0, sizeof(st));
			st.buf = cap.buf;
			st.empty = cap.empty;
			struct rm_cb *c = rm_get(cb);
			struct q1_views views;
			int32_t tile[2][4];
			float tview[2][4];
			const uint32_t fw = atomic_load(&qcp_frame_w), fh = atomic_load(&qcp_frame_h);
			const bool have_views = fw && fh && qcp_views(&views) && qcp_tiles(&views, fw, fh, tile, tview);
			struct qmc_pack pk;
			pthread_mutex_lock(&qmc.lock);
			pk = qmc.pk;
			pthread_mutex_unlock(&qmc.lock);
			bool kept_view = false;
			for (int h = 0; h < 2 && st.buf >= 0; h++) {
				const struct qmc_half_cap *hc = &cap.half[h];
				if (!hc->have) {
					st.buf = -1;
					break;
				}
				// the layers' uniforms: this command buffer's snapshot of them (settled), else the memory now
				const uint8_t *L = NULL;
				for (unsigned q = 0; c && q < c->nqsp && !L; q++)
					if (c->qsp[q].at == hc->layers && c->qsp[q].sz >= 2800)
						L = c->qsp[q].dst;
				if (!L && hmap)
					L = hmap + hc->layers;
				pthread_mutex_lock(&qmc.lock);
				const uint8_t *bm = qmc_map_locked(device_of(cb), device_of(cb)->handle, hc->b3mem);
				float B[100];
				if (bm)
					memcpy(B, bm + hc->b3off, sizeof(B));
				pthread_mutex_unlock(&qmc.lock);
				if (!L || !bm) {
					st.buf = -1;
					break;
				}
				if (!qmc_half_params(hc->frame, L, B, &st, &st.half[h], &views, have_views, tile, fw, fh, &pk)) {
					static int logged;
					if (logged++ < 4)
						LOG("stream: composited by Monado: the view outside its buffer's rows (half %d: v %.4f..%.4f, "
						    "frame %u rows, buffers made for %u, %u rows in %d pieces from %d)\n",
						    h, st.half[h].inside[1] - st.half[h].inside[3], st.half[h].inside[1] + st.half[h].inside[3], fh,
						    pk.fh, pk.h, pk.n, pk.a0[0]);
					st.buf = -1;
					break;
				}
				kept_view |= qmc_keep_view(h, &st.half[h], &st.key);
			}
			st.trivial = st.srgb && st.scale[0] == 1.0f && st.scale[1] == 1.0f && st.scale[2] == 1.0f &&
			             st.post[0] == 1.0f && st.post[1] == 1.0f && st.post[2] == 1.0f && st.floor_ == 0.0f;
			pthread_mutex_lock(&qmc.lock);
			qmc.params[cap.idx] = st;
			qmc.frames++;
			qmc.nopic += st.buf < 0;
			qmc.noview += kept_view && st.buf >= 0;
			uint64_t t = now_ns();
			if (t - qmc.log_ns > 60000000000ull) {
				if (qmc.log_ns)
					LOG("stream: composited by Monado: %u frames in 60 s (%u without a picture, %u without a view: the "
					    "last one kept), %u buffers\n",
					    qmc.frames, qmc.nopic, qmc.noview, qmc.n);
				qmc.frames = qmc.nopic = qmc.noview = 0;
				qmc.log_ns = t;
			}
			pthread_mutex_unlock(&qmc.lock);
		}
}

//! qs_mon_present, sc->mutex held: image idx's frame's picture for its Q1D_FRAME (the buffers go to Monado first).
static void qmc_frame_locked(struct qd_swapchain *sc, uint32_t idx, struct q1d_stream *out)
{
	memset(out, 0, sizeof(*out));
	out->buf = -1;
	pthread_mutex_lock(&qmc.lock);
	if (qmc.n && now_ns() - qmc.want_ns > QMC_IDLE_NS)
		qmc_release_locked(sc);
	if (idx < QD_MAX_IMAGES && qmc.params[idx].buf >= 0 && (unsigned)qmc.params[idx].buf < qmc.n) {
		if (qmc.sent_sock != sc->mon_sock + 1)
			qmc.sent = 0;
		bool ok = true;
		while (ok && qmc.sent < qmc.n) {
			struct q1d_msg m;
			memset(&m, 0, sizeof(m));
			m.type = Q1D_BUFFER;
			m.index = qmc.sent;
			m.half = Q1D_STREAM_HALF;
			m.width = qmc.w;
			m.height = qmc.h;
			m.stride_px = qmc.b[qmc.sent].stride_px;
			m.ubwc = qmc.b[qmc.sent].ubwc;
			m.stream.buf = -1;
			ok = send(sc->mon_sock, &m, sizeof(m), MSG_NOSIGNAL) == (ssize_t)sizeof(m) &&
			     qs_ahb.send_handle(qmc.b[qmc.sent].ahb, sc->mon_sock) == 0;
			qmc.sent += ok;
		}
		qmc.sent_sock = sc->mon_sock + 1;
		if (ok)
			*out = qmc.params[idx];
	}
	pthread_mutex_unlock(&qmc.lock);
}
