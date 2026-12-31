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
// The picture of an app that runs on the headset itself goes the same way since 2026-12-24 (quest1_appcopy.c): only where it is copied from,
// and when, differ.
//
// Not composited (the distortion pass runs as before): SteamVR's other versions, the copies' other paths
// (enableSimplifiedShaders), no Monado. Remote Play's spectator is composited too since 2026-12-16: Monado's copy of
// the frame for it puts the picture under the frame the same way (comp_window_mdp_spect.c). (The A/B switch of the
// work, "nocompose" in /tmp/quest1-layer, went before the branch was merged.)

#include "quest1_keep_view.h"
#include "quest1_picture.h"
#include "quest1_picture_size.h"

static _Atomic int qmc_219; //!< vrcompositor's distortion shader is 2.19.3's (quest1_compat_modules.c)
static bool qd_is_distortion(VkPipeline p); // quest1_compat_pipelines.c

struct qmc_buf
{
	AHardwareBuffer *ahb;
	VkImage img;
	VkDeviceMemory mem;
	VkImageView view;
	VkFramebuffer fb;
	VkImageView srgb_view; //!< for the walls over its picture (quest1_walls_draw.c), or none
	VkFramebuffer srgb_fb;
	uint64_t walls_ns;     //!< a stream's: when its picture got them, 0: it has none
	uint32_t baked;        //!< a stream's: the key colour taken out of its picture as it was copied (nv12_key.frag), 0: none
	int fd;
	uint32_t stride_px;
	bool ubwc;
};

//! The frame's uniforms as the skipped distortion draw of one half would have read them.
struct qmc_half_cap
{
	bool have;
	float frame[76];      //!< binding 4 (and 0): the frame's (2.19 layout, quest1's distort_layered_identity.frag)
	const uint8_t *layers; //!< binding 2: where in the stream pose's host memory
	uint64_t b3mem;       //!< binding 3: the host memory its copy came from, and where
	VkDeviceSize b3off;
	VkDescriptorSet set;  //!< that holds them, and an app's pictures (quest1_appcopy.c)
};

static struct
{
	pthread_mutex_t lock;
	struct qmc_buf b[Q1D_LINK_BUFS];
	unsigned n;
	bool failed;
	uint64_t failed_ns; //!< when it failed: tried again QMC_IDLE_NS later
	uint32_t w, h;              //!< the buffers' size
	int latest;                 //!< the buffer of the last picture copied for a composited frame, -1
	int taken;                  //!< 1 + the buffer that a frame's copy is being recorded into, 0 none
	uint32_t lent;              //!< those of the pictures that go by themselves (quest1_live.c), copied into or Monado's, a bit each
	int newest;                 //!< ... and the last one of them
	VkCommandBuffer fresh_cb;   //!< a stream's: the command buffer it was copied in
	int img_buf[QD_MAX_IMAGES]; //!< the buffer each swapchain image's frame shows, -1
	unsigned sent;              //!< buffers handed to Monado on socket sent_sock - 1
	int sent_sock;
	struct q1d_stream params[QD_MAX_IMAGES]; //!< per image, its frame's (buf -1: none)
	struct
	{
		VkCommandBuffer cb;
		int idx, buf;
		bool empty; //!< no eye pass: nothing in the frame's buffer
		bool app;   //!< an app's of the headset's own, copied at the submit
		bool look;  //!< ... that vrcompositor draws: only looked at
		bool live;  //!< a stream's whose pictures go by themselves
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
	bool of_app; //!< `latest` and `kv` are an app's
	unsigned frames, nopic, noview, made_log;
	struct qkv kv; //!< the last view of each half, for the frames that have none (qmc_keep_view)
	uint64_t log_ns;
	bool blank;       //!< nothing was ever copied into the buffers there are: they may go at any frame's end (quest1_picture_size.h)
	bool pictured;    //!< Monado has a picture that came by itself, on this connection and in these buffers
	uint64_t want_ns; //!< when a frame was last composited (qmc_want), for qmc_release_locked
	uint64_t made_ns; //!< when the last buffer was made
	unsigned misfits; //!< frames in a row whose picture has another size than the buffers
	float key[4];     //!< the last frame's key: transparent up to, opaque from, floor; whether its picture holds sRGB values
	uint32_t colour;  //!< ... and the last key colour there was
} qmc = {PTHREAD_MUTEX_INITIALIZER, .latest = -1, .img_buf = {-1, -1, -1, -1}};

//! Call with qmc.lock held: a buffer that no frame shows and no new copy goes into, -1 if none.
static int qmc_free_locked(void)
{
	for (unsigned s = 0; s < qmc.n; s++) {
		bool used = (int)s == qmc.latest || (int)s + 1 == qmc.taken || (qmc.lent >> s & 1);
		for (unsigned i = 0; i < QD_MAX_IMAGES && !used; i++)
			used = qmc.img_buf[i] == (int)s;
		if (!used)
			return (int)s;
	}
	return -1;
}

//! Call with qmc.lock held: whether a buffer is one of a frame's that is being recorded, rendered, or with Monado.
static bool qmc_in_use_locked(void)
{
	bool used = qmc.taken || qmc.lent;
	for (unsigned i = 0; i < QD_MAX_IMAGES; i++)
		used |= qmc.img_buf[i] >= 0;
	for (unsigned i = 0; i < 16; i++)
		used |= qmc.cap[i].cb && !qmc.cap[i].look;
	return used;
}

static bool ql_live(void);        // quest1_live.c
static void ql_off_locked(void);
static void ql_wanted(struct device *d);
static void ql_learn(int h, const float proj[16], const float view[16], const struct q1d_stream_half *half, const struct q1_views *v, bool have_views);
static void ql_keep_walls(const struct q1w_list *l);
static bool ql_walls_shown(void);
static bool ql_keyed(void);

//! A new connection to Monado (sc->mutex held, as qs_mon_present takes them): the buffers go to it again.
static void qmc_mon_connected(void)
{
	pthread_mutex_lock(&qmc.lock);
	qmc.sent_sock = 0;
	qmc.sent = 0;
	qmc.lent = 0; // (the last Monado's)
	qmc.pictured = false;
	ql_off_locked();
	pthread_mutex_unlock(&qmc.lock);
}

//! A buffer's objects destroyed, whichever were made.
static void qmc_buf_free(struct device *d, VkDevice device, struct qmc_buf *b)
{
	if (b->srgb_fb)
		((PFN_vkDestroyFramebuffer)d->gdpa(device, "vkDestroyFramebuffer"))(device, b->srgb_fb, NULL);
	if (b->srgb_view)
		((PFN_vkDestroyImageView)d->gdpa(device, "vkDestroyImageView"))(device, b->srgb_view, NULL);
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
	struct device *d = sc->d;
	VkDevice device = sc->device;
	const VkRenderPass own = qap_pass(d, device); // (makes what an app's copy and the walls need)
	const VkRenderPass rp = qmc.n >= Q1D_LINK_BUFS ? VK_NULL_HANDLE : qcs.rp ? qcs.rp : own;
	if (!rp)
		return false;
	const bool walls = qwd.ok; // (seen as sRGB too, as the eyes' own buffers are: the same bytes for Monado)
	const VkFormat formats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB};
	const VkImageFormatListCreateInfo fl = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO, NULL, 2, formats};
	VkExternalMemoryImageCreateInfo emi = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, walls ? &fl : NULL};
	emi.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
	VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &emi};
	ici.flags = walls ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0;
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
	VkFramebufferCreateInfo fc = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, rp, 1, &b->view, w, h, 1};
	if (r == VK_SUCCESS)
		r = ((PFN_vkCreateFramebuffer)d->gdpa(device, "vkCreateFramebuffer"))(device, &fc, NULL, &b->fb);
	if (r == VK_SUCCESS && walls) {
		vc.format = VK_FORMAT_R8G8B8A8_SRGB;
		VkResult s = d->CreateImageView(device, &vc, NULL, &b->srgb_view);
		fc.renderPass = qwd.rp;
		fc.pAttachments = &b->srgb_view;
		if (s == VK_SUCCESS)
			s = ((PFN_vkCreateFramebuffer)d->gdpa(device, "vkCreateFramebuffer"))(device, &fc, NULL, &b->srgb_fb);
		if (s != VK_SUCCESS)
			LOG("the play area's walls: no sRGB view of a buffer (%d): vrcompositor draws them\n", s);
	}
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
	qmc.blank = !qmc.n || qmc.blank;
	qmc.n++;
	qmc.made_ns = now_ns();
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
static void qmc_release_locked(struct qd_swapchain *sc, const char *why)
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
	LOG("stream: composited by Monado: %s: its %u buffers freed\n", why, qmc.n);
	qmc.n = 0;
	qmc.misfits = 0;
	qmc.sent = 0;
	qmc.latest = -1;
	qmc.lent = 0;
	qmc.taken = 0;
	qmc.pictured = false;
	ql_off_locked();
	qmc.failed = false; // (another size can be made then)
	for (unsigned i = 0; i < QD_MAX_IMAGES; i++)
		qmc.img_buf[i] = qmc.params[i].buf = -1;
}

//! At an eye's first pass with a stream running (render thread): whether this frame is composited by Monado. A buffer
//! for its copy must be free now (made if needed): the copy comes later in the frame, when the eyes' passes can no
//! longer go back to vrcompositor's images.
static bool qmc_want_size(struct qd_swapchain *sc, uint32_t w, uint32_t h)
{
	// Remote Play's spectator no longer turns it off (2026-12-16, issue #101): Monado's copy for it composites the
	// picture too (comp_window_mdp_spect.c), where vrcompositor's distortion pass cost the headset ~2 fps and showed
	// the spectator black frames as the dashboard opened or closed.
	if (!sc || !atomic_load(&qmc_219) || !qcp_inset_in_distortion() || qcp_srgb_out())
		return false;
	pthread_mutex_lock(&sc->mutex);
	bool monado = sc->mon_sock >= 0;
	pthread_mutex_unlock(&sc->mutex);
	if (!monado)
		return false;
	pthread_mutex_lock(&qmc.lock);
	const bool fits = !qmc.n || (qmc.w == w && qmc.h == h);
	if (qmc.failed && !qmc.n && now_ns() - qmc.failed_ns > QMC_IDLE_NS)
		qmc.failed = false; // (with buffers made, qmc_release_locked clears it once they go)
	bool ok = !qmc.failed && fits;
	if (ok && !ql_live() && qmc_free_locked() < 0) // (a picture that comes by itself needs none of the frame's)
		ok = qmc_make_locked(sc, w, h);
	if (ok)
		qmc.want_ns = now_ns();
	qmc.misfits = fits ? 0 : qmc.misfits + 1;
	if (q1_picture_wrong(fits, qmc.blank))
		qmc.want_ns = 0; // (qmc_frame_locked frees them at this frame's end)
	const uint32_t bh = qmc.h;
	pthread_mutex_unlock(&qmc.lock);
	if (!fits) {
		static int logged;
		if (logged++ < 4)
			LOG("stream: the picture's size changed (%ux%u, buffers %ux%u): composited by vrcompositor until "
			    "they go\n", w, h, qmc.w, bh);
	}
	return ok;
}

static bool qmc_want(struct qd_swapchain *sc)
{
	uint32_t w, h;
	q1_picture_size(atomic_load(&qcp_frame_w), atomic_load(&qcp_frame_h), &w, &h);
	return qmc_want_size(sc, w, h);
}

//! The same for a frame of an app of the headset's own.
static bool qap_want(struct qd_swapchain *sc)
{
	uint32_t eye[2], buf[2];
	pthread_mutex_lock(&qap.lock);
	const bool ready = qap_showing() && q1_app_ready(&qap.app, now_ns());
	q1_app_size(qap.app.w, qap.app.h, qs_scene_w, qs_scene_h, eye, buf);
	pthread_mutex_unlock(&qap.lock);
	if (!ready || !qmc_want_size(sc, buf[0], buf[1]))
		return false;
	memcpy(qap.eye, eye, sizeof(eye)); // (the render thread's own)
	return true;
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
//! if none (another size than the frame before's: qmc_want kept one free).
static int qmc_take(VkFramebuffer *fb, uint32_t w, uint32_t h)
{
	pthread_mutex_lock(&qmc.lock);
	int s = qmc.w == w && qmc.h == h ? qmc_free_locked() : -1; // (the first picture of a new size: vrcompositor's own copy)
	if (s >= 0) {
		*fb = qmc.b[s].fb;
		qmc.blank = false;
	}
	qmc.taken = s + 1;
	pthread_mutex_unlock(&qmc.lock);
	return s;
}

//! Call with qmc.lock held, before a picture of a stream's or of an app's: nothing is kept from the other's.
static void qmc_source_locked(bool app)
{
	if (qmc.of_app == app)
		return;
	qmc.of_app = app;
	qmc.latest = -1;
	memset(&qmc.kv, 0, sizeof(qmc.kv));
}

//! What the copy of a keyed picture takes out of it: the last frame's key, as SteamVR's uniforms had it. Its colour, 0 when none was seen yet.
static uint32_t qmc_key(struct qcp_key *k)
{
	pthread_mutex_lock(&qmc.lock);
	memcpy(k->key, qmc.key, sizeof(k->key));
	const uint32_t c = qmc.key[1] > 0 ? qmc.colour ? qmc.colour : 2 : 0; // (green, SteamVR's default: quest1_keep_view.h)
	pthread_mutex_unlock(&qmc.lock);
	const float m[4] = {c == 1 || c == 5 || c == 6, c == 2 || c == 4 || c == 6, c == 3 || c == 4 || c == 5, 0};
	memcpy(k->mask, m, sizeof(m));
	static float said[4]; // (the render thread's)
	static uint32_t said_c;
	if (c && (c != said_c || memcmp(said, k->key, sizeof(said)))) {
		LOG("stream: the key colour %u taken out as the picture is copied: gone from %.2f, opaque under %.2f, floor %.2f, %s\n", c, k->key[1], k->key[0],
		    k->key[2], k->key[3] > 0 ? "sRGB" : "linear");
		memcpy(said, k->key, sizeof(said)), said_c = c;
	}
	return c;
}

//! Whether the picture of buffer s has its key taken out already: premultiplied, with an alpha.
static bool qmc_baked(int s)
{
	pthread_mutex_lock(&qmc.lock);
	const bool r = s >= 0 && (unsigned)s < qmc.n && qmc.b[s].baked;
	pthread_mutex_unlock(&qmc.lock);
	return r;
}

//! The copy of the frame's picture into buffer s is recorded in cb: frames from now on show it.
static void qmc_copied(VkCommandBuffer cb, int s, uint32_t baked)
{
	pthread_mutex_lock(&qmc.lock);
	qmc_source_locked(false);
	qmc.b[s].baked = baked;
	qmc.latest = s;
	qmc.taken = 0;
	qmc.b[s].walls_ns = 0;
	qmc.fresh_cb = cb;
	pthread_mutex_unlock(&qmc.lock);
}

//! The picture in buffer `latest` is the one vrcompositor shows (no new copy needed), -1 if none.
static int qmc_latest(void)
{
	pthread_mutex_lock(&qmc.lock);
	int s = ql_live() ? qmc.newest : qmc.latest;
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
	if (qmc.fresh_cb == cb)
		qmc.fresh_cb = VK_NULL_HANDLE;
	pthread_mutex_unlock(&qmc.lock);
}

//! As vrcompositor draws the walls into a stream's frame: whether the picture shown last has them, and a new one could (quest1_walls.h).
static bool qmc_walls_carried(void)
{
	if (ql_live())
		return !ql_keyed() && ql_walls_shown();
	if (qcp_stream_keyed() && !qmc_baked(qmc_latest()))
		return false; // (its colour is the key: a line would be taken for it, or tinted)
	pthread_mutex_lock(&qmc.lock);
	const bool r = !qmc.of_app && qmc.latest >= 0 && q1w_carried(qmc.b[qmc.latest].walls_ns, now_ns());
	pthread_mutex_unlock(&qmc.lock);
	return r;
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
	if (k == qmc.ncopy && qmc.ncopy < 16) {
		qmc.ncopy++;
	} else { // to the end: the first one is the one not used for the longest, and goes when a new one finds no place
		if (k == qmc.ncopy)
			k = 0;
		memmove(&qmc.copy[k], &qmc.copy[k + 1], (qmc.ncopy - 1 - k) * sizeof(qmc.copy[0]));
		k = qmc.ncopy - 1;
	}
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

//! What the bindings of a draw of the distortion pass (half `half` of the display image) hold. False: its set is not known.
static bool qmc_look(VkCommandBuffer cb, int half, struct qmc_half_cap *out)
{
	struct rm_cb *c = rm_get(cb);
	if (!c)
		return false;
	struct rm_set set;
	bool known = false;
	pthread_mutex_lock(&rm_lock);
	const struct rm_set *pe = rm_set_find(c->slot[0].orig);
	if (pe && !pe->bad) {
		set = *pe;
		known = true;
	}
	pthread_mutex_unlock(&rm_lock);
	if (!known)
		return false;
	struct qmc_half_cap h = {0};
	bool frame = false, layers = false, b3 = false;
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
		} else if (set.buf[k].binding == 2 && qsp_host(m)) {
			h.layers = qsp_host(m) + o + set.buf[k].off;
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
	pthread_mutex_unlock(&qmc.lock);
	static int logged;
	if (!h.have && logged++ < 8)
		LOG("stream: composited by Monado: a distortion draw's uniforms not found (frame %d, layers %d, re-projection "
		    "%d)\n",
		    frame, layers, b3);
	h.set = c->slot[0].orig;
	*out = h;
	return true;
}

//! Call with qmc.lock held: the notes of command buffer cb.
static unsigned qmc_cap_locked(VkCommandBuffer cb)
{
	unsigned i = 0;
	while (i < 16 && qmc.cap[i].cb && qmc.cap[i].cb != cb)
		i++;
	if (i == 16)
		i = 0;
	if (qmc.cap[i].cb != cb) {
		memset(&qmc.cap[i], 0, sizeof(qmc.cap[i]));
		qmc.cap[i].cb = cb;
	}
	return i;
}

//! An app's frame that vrcompositor draws itself, at each draw of its distortion pass: noted as one of ours would be, and only looked at
//! at the submit (qmc_submit), to know whether the next ones can go to Monado (quest1_appcopy.c).
static void qap_learn(VkCommandBuffer cb)
{
	pthread_mutex_lock(&qs_cbst_lock);
	typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	const int half = e ? e->dist_half : -1;
	const VkPipeline pipe = e ? (VkPipeline)e->pipe : VK_NULL_HANDLE;
	pthread_mutex_unlock(&qs_cbst_lock);
	struct qmc_half_cap h = {0};
	if (half < 0 || half > 1 || !atomic_load(&qmc_219) || !qd_is_distortion(pipe) || !qmc_look(cb, half, &h))
		return;
	pthread_mutex_lock(&qmc.lock);
	const unsigned i = qmc_cap_locked(cb);
	qmc.cap[i].app = qmc.cap[i].look = true;
	qmc.cap[i].half[half] = h;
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
	struct qmc_half_cap h = {0};
	if (!qmc_look(cb, half, &h))
		return;
	const bool app = !qs_streaming(), live = !app && ql_live();
	pthread_mutex_lock(&qmc.lock);
	qmc_source_locked(app);
	const unsigned i = qmc_cap_locked(cb);
	qmc.cap[i].idx = idx;
	qmc.cap[i].buf = app || live ? 0 : qmc.latest; // (an app's is known at the submit, a live one's to Monado)
	qmc.cap[i].app = app;
	qmc.cap[i].live = live;
	qmc.cap[i].empty = empty;
	qmc.cap[i].half[half] = h;
	qmc.img_buf[idx] = app || live ? -1 : qmc.latest;
	pthread_mutex_unlock(&qmc.lock);
}

//! r = a * b, 4x4 as SPIR-V's row-major uniforms store them (element (row i, column j) at [4 i + j]; vectors are rows)
static void qmc_mul(const float *a, const float *b, float *r)
{
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++)
			r[4 * i + j] = a[4 * i] * b[j] + a[4 * i + 1] * b[4 + j] + a[4 * i + 2] * b[8 + j] + a[4 * i + 3] * b[12 + j];
}

//! Which of the three pictures the pass draws (q1_app_slot), from the layers' uniforms L and the eye's B.
static uint32_t qmc_slot(const uint8_t *L, const float *B)
{
	return q1_app_slot_of(L, B);
}

//! Where a game's layer says which of its pictures are finished (quest1_app_done.h): in the memory of one of vrcompositor's semaphores, the one that
//! was written last. Looked for when that one says nothing new.
static const struct q1_app_page *qap_page(void)
{
	static uint64_t tried;
	const uint64_t now = now_ns();
	if (qap.page && now - qap.page->sh->app.ns < 50000000ull)
		return &qap.page->sh->app;
	if (now - tried > 100000000ull) {
		tried = now;
		struct tsem *old = qap.page, *last = old;
		pthread_mutex_lock(&g_sem_lock);
		for (struct tsem *t = g_sems; t; t = t->next)
			if (t->sh->app.ns && (!last || t->sh->app.ns > last->sh->app.ns))
				last = t;
		if (last != old)
			atomic_fetch_add(&last->refs, 1);
		pthread_mutex_unlock(&g_sem_lock);
		qap.page = last;
		if (old && last != old)
			tsem_put(old);
	}
	return qap.page ? &qap.page->sh->app : NULL;
}

//! An app's frame, at its submit: whether it takes the newest finished picture in the place of its own, or the last copy once more (quest1_app_done.h). B, the
//! caller's copy, is made to say so: whatever reads a picture's place, pose or view asks qmc_slot, and gets those of the same one. False: the last
//! copy. *number: SteamVR's of the picture taken.
static unsigned qap_blind;                                        //!< new ones shown though not known to be finished
static unsigned qap_newest, qap_last, qap_unproven, qap_counted; //!< for the log (the render thread's): frames that took the newest, the last copy, one
                                                                //!< not known; and those whose textures did not tell
static bool qap_take(struct device *d, VkDescriptorSet set, const uint8_t *L, float *B, uint32_t *number)
{
	const uint32_t own = qmc_slot(L, B);
	uint32_t numbers[3];
	enum q1_done done[3];
	for (int i = 0; i < 3; i++) // (what is known of each picture starts with its number)
		memcpy(&numbers[i], L + Q1_RING_PICS_AT + (size_t)i * Q1_RING_PIC, 4);
	q1_done_look(&qap.reader, qap_page(), numbers, now_ns(), done);
	VkImageView view[3] = {0};
	pthread_mutex_lock(&rm_lock);
	const struct rm_set *e = rm_set_find(set);
	for (int i = 0; e && i < 3; i++)
		view[i] = e->app[i].imageView;
	pthread_mutex_unlock(&rm_lock);
	qap.take.sure = qov_look(d, qap_page(), view, numbers, now_ns(), done);
	qap_counted += !qap.take.sure;
	const struct q1_app_page *const said = qap_page();
	const uint64_t spoke = said ? __atomic_load_n(&said->ns, __ATOMIC_SEQ_CST) : 0, at = now_ns();
	qap.take.hushed = spoke && at > spoke && at - spoke > Q1_DONE_STALE_NS;
	static uint64_t done_was;
	const uint64_t done_now = said ? __atomic_load_n(&said->done, __ATOMIC_SEQ_CST) : 0;
	qap.take.idle = spoke && done_now == done_was;
	done_was = done_now;
	const struct q1_take_pic p[3] = {{numbers[0], done[0]}, {numbers[1], done[1]}, {numbers[2], done[2]}};
	pthread_mutex_lock(&qmc.lock);
	const bool copy = qmc.latest >= 0;
	pthread_mutex_unlock(&qmc.lock);
	const uint32_t s = q1_take(copy ? &qap.take : &(struct q1_take){0}, p, own, now_ns());
	static uint64_t doubt;
	static unsigned doubts;
	if (qap.take.doubt_ns != doubt && doubts++ < 20) {
		const struct q1_app_page *d = qap_page();
		LOG("an app's pictures %u %u %u, finished as far as is known: %d %d %d, are taken as before for a while: %u was shown last, %lld seen, %llu "
		    "submitted, %llu finished, %lld between them\n",
		    numbers[0], numbers[1], numbers[2], done[0], done[1], done[2], qap.take.shown, (long long)qap.reader.count, d ? (unsigned long long)d->sent : 0ull,
		    d ? (unsigned long long)d->done : 0ull, (long long)qap.reader.off);
	}
	// What was learnt led there, or a hitch did. It is no longer sure of itself, but it stays until a frame says otherwise: in a game that keeps
	// each vsync the last submission has the same age at every frame, maybe never one that votes, and with nothing known 50 to 59 pictures of 71 were
	// shown until its next hitch (2026-12-26). q1_take believes it again once it has proved right.
	if (qap.take.doubt_ns > doubt && qap.reader.votes > Q1_DONE_VOTES)
		qap.reader.votes = Q1_DONE_VOTES;
	doubt = qap.take.doubt_ns;
	qap_newest += s != Q1_TAKE_LAST && s != own;
	qap_last += s == Q1_TAKE_LAST;
	qap_unproven += s == own && p[own].done == Q1_DONE_UNKNOWN;
	qap_blind += s != Q1_TAKE_LAST && p[s].done != Q1_DONE_YES && p[s].number != qap.take.shown;
	if (s == Q1_TAKE_LAST)
		return false;
	*number = p[s].number;
	q1_app_take_slot(B, s);
	return true;
}

//! A frame that shows an app's picture, at its submit (the render thread's): the log says every 5 s how many of the app's own come. last: it was the
//! last copy once more.
static void qap_seen(const uint8_t *L, const float *B, bool last)
{
	static struct q1_app_seen seen;
	static uint64_t since;
	const uint32_t slot = qmc_slot(L, B);
	const uint64_t now = now_ns();
	uint8_t pose[sizeof(seen.pose)];
	memcpy(pose, last ? seen.pose : L + 16 + (size_t)slot * 928 + 32 + 256, sizeof(pose));
	q1_app_seen(&seen, last ? seen.slot : slot, pose, now);
	static struct menuhold_steady steady;
	if (seen.at_ns == now && menuhold_plays(&steady, now))
		menuhold_mark_played(); // its loading is over: the menus' pages go on for good (q1_menuhold.h)
	if (now - since < 5000000000ull)
		return;
	if (since && now - since < 7000000000ull)
		LOG("an app's own pictures: %.1f a second (%u frames showed the one before again, %u never shown, %u not for as long as the one "
		    "before, the longest %.0f ms); %u frames took the newest finished one in the place of their own, %u the last once more as theirs was "
		    "not finished, %u one of which that is not known; %u went by the count, %u new ones shown unproven\n",
		    seen.news * 1e9 / (double)(now - since), seen.again, seen.passed, seen.uneven, (double)seen.longest_ns / 1e6, qap_newest, qap_last,
		    qap_unproven, qap_counted, qap_blind);
	qap_newest = qap_last = qap_unproven = qap_counted = qap_blind = 0;
	since = now;
	q1_app_seen_told(&seen);
}

//! One half's parameters from what its distortion draw would have read: F the frame's uniforms, L the layers' (2800
//! bytes), B the eye's (100 floats). Shader names: distort_vs_reproject_layered / distort_ps_layered of 2.19.3.
static bool qmc_half_params(const float *F, const uint8_t *L, const float *B, struct q1d_stream *st,
                            struct q1d_stream_half *out, const struct q1_views *views, bool have_views,
                            const float tile[2][4])
{
	const uint32_t *Fu = (const uint32_t *)(const void *)F;
	const uint32_t layer = qmc_slot(L, B); // the layer the picture is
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
	q1p_world(t1, z0, out->world);
	q1p_clip(m4, m0, out->clip); // (h is the two together: quest1_keep_view.h)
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
	out->own_buf = out->none = 0;
	out->ncover = Q1D_COVER_ALL; // (qer_cover says it)
	// the inset over this eye's view (qd_push_insets: per half of the atlas, the top one for the view above 0.5)
	memset(out->place, 0, sizeof(out->place));
	memset(out->tile, 0, sizeof(out->tile));
	const int ah = out->inside[1] < 0.5f ? 0 : 1;
	for (int e = 0; have_views && e < 2; e++) {
		const float *w = views->wide[e];
		if (((w[1] + w[3]) * 0.5f < 0.5f ? 0 : 1) != ah)
			continue;
		memcpy(out->place, views->inset[e], sizeof(out->place));
		memcpy(out->tile, tile[ah], sizeof(out->tile));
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

static void qer_cover(int idx, int e, struct q1d_stream_half *out); // quest1_eyerect.c

//! Where a half's picture is, for the walls over it (quest1_walls.h): from what qmc_half_params read, before qap_submit moves it.
static void qw_pic(struct q1w_pic *p, const float *F, const uint8_t *L, const float *B, const struct q1d_stream_half *half)
{
	const uint8_t *e = L + 16 + (size_t)qmc_slot(L, B) * 928 + 32 + (((const uint32_t *)(const void *)F)[72] ? 448 : 0);
	memcpy(p->proj, e, sizeof(p->proj));
	memcpy(p->view, e + 256, sizeof(p->view));
	memcpy(p->pose, B, sizeof(p->pose));
	memcpy(p->uv, half->uv, sizeof(p->uv));
	p->have = true;
}

//! The frame of command buffer cb, an app's, at its submit: its picture (tex, by half; have: the halves with a view of it) copied into a free
//! buffer with the walls over it (pic: where they go; *walls: they are there), and st's places moved there. False when that cannot be done;
//! the frame's command buffer for the copy in *extra.
static bool qap_submit(struct device *d, VkCommandBuffer cb, const struct qap_tex tex[2], const bool have[2], const struct q1w_pic pic[2],
                       struct q1d_stream *st, VkCommandBuffer *extra, bool *walls)
{
	pthread_mutex_lock(&qmc.lock);
	const int last = qmc.latest, s = qmc_free_locked();
	const VkFramebuffer fb = s >= 0 ? qmc.b[s].fb : VK_NULL_HANDLE;
	struct qwd_over over = {.fb = s >= 0 ? qmc.b[s].srgb_fb : VK_NULL_HANDLE};
	const uint32_t w = qmc.w, h = qmc.h;
	qmc.blank = false;
	pthread_mutex_unlock(&qmc.lock);
	const uint32_t *eye = qap.eye;
	if (h != 2 * (eye[1] + 2 * Q1_APP_EDGE) || w != eye[0])
		return false;
	for (int k = 0; k < 2; k++)
		if (have[k])
			q1_app_place(k, eye[1], h, st->half[k].uv, st->half[k].inside);
	const bool encode = q1_app_encode(&st->srgb);
	if (!have[0] || !have[1]) { // (a frame between two of the app's: the last picture, from where it was last seen, qmc_keep_view)
		st->buf = last;
		return true;
	}
	if (!tex[0].view || !tex[1].view || !fb)
		return false;
	qw_app_picture(st->half[0].clip);
	over.n = q1w_app_parts(over.part, eye);
	over.l = qw_over(cb, pic, over.part, over.n, qwd.ok && over.fb);
	*extra = qap_record(d, fb, w, h, eye, tex, encode, over.l ? &over : NULL);
	if (!*extra)
		return false;
	*walls = over.l != NULL;
	st->buf = s;
	return true;
}

//! The frame of command buffer cb, a stream's, at its submit: the walls that vrcompositor drew in it, or left out, over its picture if that is a
//! new one; the command buffer for it in *extra. st: the frame's, with the views it shows; pic: with its own eyes' poses.
static void qmc_walls(struct device *d, VkCommandBuffer cb, struct q1w_pic pic[2], const struct q1d_stream *st, VkCommandBuffer *extra)
{
	static struct q1w_pic seen[2]; // (the render thread's: a frame without a view of the picture shows it where it was last seen, qmc_keep_view)
	for (int h = 0; h < 2; h++) {
		if (pic[h].have && pic[h].proj[0] != 0 && pic[h].uv[2] != pic[h].uv[0]) {
			seen[h] = pic[h];
		} else if (pic[h].have && seen[h].have) {
			memcpy(seen[h].pose, pic[h].pose, sizeof(pic[h].pose));
			pic[h] = seen[h];
		}
	}
	if (!atomic_load(&qw_noted))
		return;
	if (st->live) { // the next pictures get them, as they come (quest1_live.c)
		struct qwd_over l = {.n = 0};
		pthread_mutex_lock(&qmc.lock);
		const uint32_t bw = qmc.w, bh = qmc.h;
		pthread_mutex_unlock(&qmc.lock);
		bool fits = qwd.ok && st->srgb && !ql_keyed();
		for (int k = 0; k < 2 && fits; k++) {
			const uint32_t n = q1w_link_parts(&l.part[l.n], k, st->half[k].uv, st->half[k].place, st->half[k].tile, bw, bh);
			fits = n > 0;
			l.n += n;
		}
		ql_keep_walls(qw_over(cb, pic, l.part, l.n, fits));
		qw_done(cb, ql_walls_shown());
		return;
	}
	const int s = st->buf;
	pthread_mutex_lock(&qmc.lock);
	const bool there = s >= 0 && (unsigned)s < qmc.n, fresh = there && qmc.fresh_cb == cb && qmc.latest == s;
	struct qwd_over over = {.fb = there ? qmc.b[s].srgb_fb : VK_NULL_HANDLE};
	bool drawn = there && qmc.b[s].walls_ns;
	const uint32_t w = qmc.w, h = qmc.h;
	pthread_mutex_unlock(&qmc.lock);
	// (a keyed picture holds nothing of the key when the copy took it out: the walls go over it as over a layer with an alpha)
	bool can = there && qwd.ok && over.fb && st->srgb && (qmc_baked(s) || (!st->key && !qcp_stream_keyed()));
	for (int k = 0; k < 2 && can && fresh; k++) {
		const uint32_t n = q1w_link_parts(&over.part[over.n], k, st->half[k].uv, st->half[k].place, st->half[k].tile, w, h);
		can = n > 0;
		over.n += n;
	}
	over.l = qw_over(cb, pic, over.part, over.n, can);
	if (fresh && over.l && !*extra) {
		*extra = qap_over(d, &over);
		drawn = *extra != VK_NULL_HANDLE;
		pthread_mutex_lock(&qmc.lock);
		qmc.b[s].walls_ns = drawn ? now_ns() : 0;
		pthread_mutex_unlock(&qmc.lock);
	}
	qw_done(cb, drawn);
}

//! A frame of an app whose picture was not found: made one of the last picture, with no view of it (qmc_keep_view has the last).
static void qmc_last(struct q1d_stream *st)
{
	const uint32_t empty = st->empty;
	memset(st, 0, sizeof(*st));
	pthread_mutex_lock(&qmc.lock);
	st->buf = qmc.latest;
	pthread_mutex_unlock(&qmc.lock);
	st->empty = empty;
	st->srgb = 1;
	for (int c = 0; c < 3; c++)
		st->scale[c] = st->post[c] = 1.0f;
}

//! vkQueueSubmit, after the stream pose's snapshots are settled (qsp_submit): the parameters of each composited frame
//! in these command buffers, for its Q1D_FRAME. An app's picture is copied, and a stream's gets its walls, by a command buffer to run after
//! submits[*at]'s: returned.
static VkCommandBuffer qmc_submit(uint32_t n, const VkSubmitInfo *submits, uint32_t *at)
{
	VkCommandBuffer extra = VK_NULL_HANDLE;
	if (!atomic_load(&qmc_219))
		return extra;
	for (uint32_t s = 0; s < n; s++)
		for (uint32_t k = 0; k < submits[s].commandBufferCount; k++) {
			VkCommandBuffer cb = submits[s].pCommandBuffers[k];
			pthread_mutex_lock(&qmc.lock);
			unsigned i = 0;
			while (i < 16 && qmc.cap[i].cb != cb)
				i++;
			if (i == 16) {
				pthread_mutex_unlock(&qmc.lock);
				qw_done(cb, false);
				if (!qs_streaming())
					qk_submit(device_of(cb), cb); // (SteamVR's home, a menu over it: the controllers it had)
				continue;
			}
			typeof(qmc.cap[0]) cap = qmc.cap[i];
			qmc.cap[i].cb = VK_NULL_HANDLE;
			pthread_mutex_unlock(&qmc.lock);
			struct q1d_stream st;
			memset(&st, 0, sizeof(st));
			st.buf = cap.buf;
			st.empty = cap.empty;
			st.live = cap.live;
			if (cap.empty) // (no eye was drawn: the menu is closed)
				q1_veil_asked(&qs_veil, 0, now_ns());
			struct rm_cb *c = rm_get(cb);
			struct q1_views views;
			float tile[2][4];
			const bool have_views = !cap.app && qcp_views(&views) && qcp_inset_views(&views, tile);
			bool kept_view = false, walls = false, have_app[2] = {false, false};
			struct q1w_pic pic[2] = {{0}};
			struct qap_tex tex[2] = {{0}};
			bool again = false; // an app's last copy once more
			uint32_t number = 0, place = 3;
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
				if (!L)
					L = hc->layers;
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
				if (cap.app && h == 0) {
					again = !qap_take(device_of(cb), hc->set, L, B, &number);
					pthread_mutex_lock(&qmc.lock);
					qmc.kv.longer_ns = again ? Q1_TAKE_IDLE_NS : 0; // (the last copy may stay that long)
					pthread_mutex_unlock(&qmc.lock);
					place = qmc_slot(L, B);
				} else if (cap.app && !again) {
					q1_app_take_slot(B, place); // (both eyes the same one)
				}
				if (!qmc_half_params(hc->frame, L, B, &st, &st.half[h], &views, have_views, tile)) {
					static int logged;
					if (logged++ < 4)
						LOG("stream: composited by Monado: half %d without parameters\n", h);
					st.buf = -1;
					break;
				}
				qw_pic(&pic[h], hc->frame, L, B, &st.half[h]);
				if (h == 0 && (cap.app || cap.look) && st.half[h].inside[2] > 0.0f)
					qap_seen(L, B, again);
				if (!cap.app && !cap.look)
					ql_learn(h, pic[h].proj, pic[h].view, &st.half[h], &views, have_views);
				if (cap.app) {
					const uint32_t slot = qmc_slot(L, B);
					tex[h] = qap_of_set(hc->set, slot);
					if (again) // (no view of its own: qmc_keep_view gives it the one that the copy was shown with)
						memset(st.half[h].inside, 0, sizeof(st.half[h].inside));
					have_app[h] = st.half[h].inside[2] > 0.0f && st.half[h].inside[3] > 0.0f;
					static unsigned missing;
					if (have_app[h] && !tex[h].view && missing++ < 12) {
						uint32_t newest, own;
						memcpy(&newest, L, 4);
						memcpy(&own, &B[96], 4);
						qap_told("is not known", h, hc->set, slot, newest, own);
					}
					st.key = 0; // (vrcompositor's shader keys a stream's only, qd_plain_pipeline)
				}
				if (!cap.app)
					kept_view |= qmc_keep_view(h, &st.half[h], &st.key);
				if (!cap.empty && !cap.app)
					qer_cover(cap.idx, h, &st.half[h]);
			}
			if (cap.look)
				qw_done(cb, false); // (none)
			else if (!cap.app) {
				if (st.buf >= 0)
					ql_wanted(device_of(cb));
				VkCommandBuffer cbx = VK_NULL_HANDLE;
				if (!extra)
					qmc_walls(device_of(cb), cb, pic, &st, &cbx);
				qw_done(cb, false); // (nothing, after it)
				qk_submit(device_of(cb), cb); // the controllers it had (quest1_ctrls.c)
				if (cbx) {
					extra = cbx;
					*at = s;
				}
			}
			if (cap.look) {
				if (st.buf >= 0 && have_app[0] && have_app[1])
					qap_looked(tex);
				continue;
			}
			if (cap.app) {
				VkCommandBuffer cbx = VK_NULL_HANDLE;
				const bool uniforms = st.buf >= 0;
				const bool covered = qs_covered(cap.idx, 3); // (the room view hides it)
				const bool ok = covered || (uniforms && !extra && qap_submit(device_of(cb), cb, tex, have_app, pic, &st, &cbx, &walls));
				if (covered)
					st.buf = -1;
				qw_done(cb, again && ok && !covered ? qap.walls : walls);
				if (!ok) // (the last picture, from where it was last seen, rather than none)
					qmc_last(&st);
				if (ok && cbx) {
					extra = cbx;
					*at = s;
					q1_took(&qap.take, number, now_ns());
					qap.walls = walls;
				}
				for (int h = 0; h < 2; h++) {
					kept_view |= qmc_keep_view(h, &st.half[h], &st.key);
					if (!cap.empty)
						qer_cover(cap.idx, h, &st.half[h]); // (this frame's, not the kept view's)
				}
				pthread_mutex_lock(&qap.lock);
				if (!ok) {
					q1_app_failed(&qap.app, now_ns());
					if (qap.said++ < 40)
						LOG("an app's picture was not found at the submit (uniforms %d, textures %d %d): the old way for a while\n",
						    uniforms, tex[0].view != 0, tex[1].view != 0);
				} else if (cbx && (q1_app_placeholder(tex[0].w, tex[0].h) || q1_app_placeholder(tex[1].w, tex[1].h))) {
					q1_app_given(&qap.app, qap.app.w, qap.app.h, now_ns());
				} else if (cbx && !q1_app_given(&qap.app, tex[0].w, tex[0].h, now_ns()) && qap.said++ < 40) {
					LOG("an app's picture is %ux%u an eye now: the old way for a while\n", tex[0].w, tex[0].h);
				}
				pthread_mutex_unlock(&qap.lock);
			}
			st.trivial = st.srgb && st.scale[0] == 1.0f && st.scale[1] == 1.0f && st.scale[2] == 1.0f &&
			             st.post[0] == 1.0f && st.post[1] == 1.0f && st.post[2] == 1.0f && st.floor_ == 0.0f;
			pthread_mutex_lock(&qmc.lock);
			if (!cap.app && st.buf >= 0) {
				memcpy(qmc.key, (float[4]){st.key_lo, st.key_hi, st.key_min, st.srgb ? 1.0f : 0.0f}, sizeof(qmc.key));
				qmc.colour = st.key ? st.key : qmc.colour;
				// (what was done to the picture counts, whatever this frame's key says: its colour is gone from it)
				st.baked = st.live ? 0 : qmc.b[st.buf].baked;
				st.key = st.baked ? st.baked : st.key;
			}
			atomic_store(&qd_empty_frames, st.live && st.empty && st.buf >= 0 ? atomic_load(&qd_empty_frames) + 1 : 0);
			atomic_store(&qd_empty_ns, now_ns());
			qmc.params[cap.idx] = st;
			if (cap.app) {
				qmc.img_buf[cap.idx] = st.buf;
				if (st.buf >= 0)
					qmc.latest = st.buf;
			}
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
	return extra;
}

//! Call with sc->mutex and qmc.lock held: Monado has the buffers, each sent once on a connection.
static bool qmc_send_locked(struct qd_swapchain *sc)
{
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
	return ok;
}

//! qs_mon_present, sc->mutex held: image idx's frame's picture for its Q1D_FRAME (the buffers go to Monado first).
static void qmc_frame_locked(struct qd_swapchain *sc, uint32_t idx, struct q1d_stream *out)
{
	memset(out, 0, sizeof(*out));
	out->buf = -1;
	pthread_mutex_lock(&qmc.lock);
	if (qmc.n && now_ns() - qmc.want_ns > QMC_IDLE_NS)
		qmc_release_locked(sc, "nothing composited for 10 s");
	else if (qmc.n && q1_app_refit(qmc.misfits, qmc_in_use_locked(), qmc.made_ns, now_ns()))
		qmc_release_locked(sc, "the picture has another size");
	if (idx < QD_MAX_IMAGES && qmc.params[idx].buf >= 0 && (unsigned)qmc.params[idx].buf < qmc.n) {
		if (qmc_send_locked(sc))
			*out = qmc.params[idx];
		// (no picture of its own. One that was recorded before the pictures went back to the frames still has Monado's last one: without it, it was
		// black for each picture that could not go by itself, until 2026-12-24)
		if (out->buf >= 0 && out->live && !qmc.pictured)
			out->buf = -1;
	}
	pthread_mutex_unlock(&qmc.lock);
}

#include "quest1_live.c"
#include "quest1_ctrls_draw.c"
