// quest1_roomview: the room view under a keyed stream, in a picture of its own, half as large as the eyes.
// Part of quest1_scanout.c (included by quest1_scanout_cmds.c, after quest1_pagecut.c: one translation unit with quest1_compat.c).
//
// With the room view on, vrcompositor draws the cameras' picture over both eyes, 1500 x 1664 each, before anything else, and Monado puts the
// PC's keyed picture between that and the panels. The eyes then held something everywhere: 1.9 ms of GPU to draw it, 1.3 to clear both
// eyes, colour and depth, and a warp that read two pictures everywhere (2026-12-24, docs/performance.md). The cameras are 640 x 480 for a wider
// view than an eye's: at half the eyes' size nothing of them is lost.
//
// So that one draw goes into a picture of its own, both eyes side by side, one for each of the swapchain's images, and Monado puts it behind
// the keyed picture (q1d_stream_half's `room`). The eyes hold the panels, the controllers and the laser, as without a room view. The draw is the
// same, with the same uniforms, through a twin of its pipeline: no depth, another render pass, the viewport halved.
//
// Over a game that runs on the headset itself the room is drawn as SteamVR does, and the game under it is left out instead (qs_room_over). Tried there on
// 2026-12-29 and slower: the room in this picture, in the place of the game's. Gorilla Tag had 54 pictures a second for 67, as Monado's warp took 27 % of the GPU for 16:
// a picture beside the frame costs it more than the room's draw at half the size saves.
//
// Not when the stream has no key, when something was drawn before it, or while its buffers are not there: drawn as SteamVR does then.
// "fullroom" in /tmp/quest1-layer turns it off.

_Static_assert(QD_MAX_IMAGES <= sizeof(qs_room_over), "a place for each image");

static struct
{
	pthread_mutex_t lock;
	struct
	{
		AHardwareBuffer *ahb;
		VkImage img;
		VkDeviceMemory mem;
		VkImageView view;
		VkFramebuffer fb;
		int fd;
		uint32_t stride_px;
		bool ubwc;
	} b[QD_MAX_IMAGES];
	uint32_t w, h;
	bool made, running, done;
	uint64_t failed_ns, used_ns;
	pthread_t thread;
	int sent_sock;                //!< Monado has them, on socket sent_sock - 1
	uint8_t drawn[QD_MAX_IMAGES]; //!< the halves of each image's frame that have theirs
} qrv = {PTHREAD_MUTEX_INITIALIZER};
_Static_assert(QD_MAX_IMAGES <= Q1D_STREAM_BUFS - Q1D_ROOM_BUFS_AT, "a room view's buffer for each image");

static VkPipeline qd_room_small(VkPipeline p);     // quest1_compat_pipelines.c
static VkPipeline qd_room_pipeline(VkPipeline p);  // (the same)
static VkPipeline qd_plain_pipeline(VkPipeline p); // (the same)
static VkRenderPass qrv_pass(struct device *d, VkDevice device);
static bool qcp_stream_keyed(void); // quest1_modifier_copy.c

static void *qrv_make(void *arg)
{
	struct qd_swapchain *sc = arg;
	struct device *d = sc->d;
	const struct sched_param normal = {.sched_priority = 0};
	pthread_setschedparam(pthread_self(), SCHED_OTHER, &normal);
	pthread_setname_np(pthread_self(), "q1 room view");
	const VkFormat formats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB};
	const VkImageFormatListCreateInfo fl = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO, NULL, 2, formats};
	VkExternalMemoryImageCreateInfo emi = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, &fl};
	emi.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
	const uint32_t w = qs_scene_w / 2 * 2, h = qs_scene_h / 2;
	const VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &emi, VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT, VK_IMAGE_TYPE_2D,
	                               VK_FORMAT_R8G8B8A8_UNORM, {w, h, 1}, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
	                               VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL,
	                               VK_IMAGE_LAYOUT_UNDEFINED};
	const VkRenderPass rp = qrv_pass(d, sc->device);
	VkResult r = rp ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
	for (int k = 0; k < QD_MAX_IMAGES && r == VK_SUCCESS; k++) {
		typeof(qrv.b[0]) *b = &qrv.b[k];
		b->fd = -1;
		r = qs_import(sc, &ici, &b->ahb, &b->img, &b->mem, &b->fd, &b->stride_px, &b->ubwc);
		const VkImageViewCreateInfo vc = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, b->img, VK_IMAGE_VIEW_TYPE_2D,
		                                  VK_FORMAT_R8G8B8A8_SRGB, {0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
		if (r == VK_SUCCESS)
			r = d->CreateImageView(sc->device, &vc, NULL, &b->view);
		const VkFramebufferCreateInfo fc = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, NULL, 0, rp, 1, &b->view, w, h, 1};
		if (r == VK_SUCCESS)
			r = ((PFN_vkCreateFramebuffer)d->gdpa(sc->device, "vkCreateFramebuffer"))(sc->device, &fc, NULL, &b->fb);
	}
	pthread_mutex_lock(&qrv.lock);
	qrv.w = w, qrv.h = h;
	qrv.used_ns = now_ns();
	qrv.made = r == VK_SUCCESS;
	qrv.failed_ns = r == VK_SUCCESS ? 0 : now_ns();
	qrv.done = true;
	pthread_mutex_unlock(&qrv.lock);
	LOG("room view: %d buffers %ux%u of its own (%s): %d\n", QD_MAX_IMAGES, w, h, qrv.b[0].ubwc ? "UBWC" : "linear", r);
	return NULL;
}

//! Call with qrv.lock held: whether the buffers are there; asks for them the first time (render thread)
static bool qrv_ready_locked(struct qd_swapchain *sc)
{
	if (!qrv.made && !qrv.running && (!qrv.failed_ns || now_ns() - qrv.failed_ns > QH_AGAIN_NS)) {
		qrv.done = false;
		qrv.running = pthread_create(&qrv.thread, NULL, qrv_make, sc) == 0;
		qrv.failed_ns = qrv.running ? 0 : now_ns();
	}
	return qrv.made;
}

//! Call with qrv.lock held, no frame being recorded or shown has one of them: all of it goes (with the swapchain, or unused for a while)
static void qrv_free_locked(struct qd_swapchain *sc)
{
	if (qrv.running) {
		if (!qrv.done) { // (it still needs the lock)
			pthread_mutex_unlock(&qrv.lock);
			pthread_join(qrv.thread, NULL);
			pthread_mutex_lock(&qrv.lock);
		} else {
			pthread_join(qrv.thread, NULL);
		}
	}
	qrv.running = qrv.done = false;
	struct device *d = sc->d;
	for (uint32_t k = 0; k < QD_MAX_IMAGES; k++) {
		typeof(qrv.b[0]) *b = &qrv.b[k];
		if (qrv.sent_sock && qrv.sent_sock == sc->mon_sock + 1) {
			struct q1d_msg m;
			memset(&m, 0, sizeof(m));
			m.type = Q1D_BUFFER;
			m.index = Q1D_ROOM_BUFS_AT + k;
			m.half = Q1D_STREAM_HALF;
			m.stream.buf = -1;
			send(sc->mon_sock, &m, sizeof(m), MSG_NOSIGNAL);
		}
		if (b->fb)
			((PFN_vkDestroyFramebuffer)d->gdpa(sc->device, "vkDestroyFramebuffer"))(sc->device, b->fb, NULL);
		if (b->view)
			((PFN_vkDestroyImageView)d->gdpa(sc->device, "vkDestroyImageView"))(sc->device, b->view, NULL);
		if (b->img)
			sc->DestroyImage(sc->device, b->img, NULL);
		if (b->mem)
			sc->FreeMemory(sc->device, b->mem, NULL);
		if (b->ahb)
			qs_ahb.release(b->ahb);
		memset(b, 0, sizeof(*b));
	}
	memset(qrv.drawn, 0, sizeof(qrv.drawn));
	qrv.made = false;
	qrv.sent_sock = 0;
}

//! Swapchain image idx gets a new frame.
static void qrv_reserved(int idx)
{
	if (idx < 0 || idx >= QD_MAX_IMAGES)
		return;
	pthread_mutex_lock(&qrv.lock);
	qrv.drawn[idx] = 0;
	pthread_mutex_unlock(&qrv.lock);
	atomic_store(&qs_room_over[idx], 0);
}

//! A new connection to Monado: the buffers go to it again.
static void qrv_mon_connected(void)
{
	pthread_mutex_lock(&qrv.lock);
	qrv.sent_sock = 0;
	pthread_mutex_unlock(&qrv.lock);
}

static VkRenderPass qrv_pass(struct device *d, VkDevice device)
{
	static VkRenderPass rp;
	static pthread_mutex_t l = PTHREAD_MUTEX_INITIALIZER;
	pthread_mutex_lock(&l);
	if (!rp) {
		// (all of a half is drawn, and what is not is black: cleared)
		const VkAttachmentDescription att = {0, VK_FORMAT_R8G8B8A8_SRGB, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR,
		                                     VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
		                                     VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL};
		const VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
		const VkSubpassDescription sub = {0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, NULL, 1, &ref};
		const VkSubpassDependency dep[2] = {
		    {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_ACCESS_MEMORY_WRITE_BIT,
		     VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
		    {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
		     VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT, 0},
		};
		const VkRenderPassCreateInfo rc = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, NULL, 0, 1, &att, 1, &sub, 2, dep};
		if (d->CreateRenderPass(device, &rc, NULL, &rp) != VK_SUCCESS)
			rp = VK_NULL_HANDLE;
	}
	const VkRenderPass r = rp;
	pthread_mutex_unlock(&l);
	return r;
}

//! Before an indexed draw in an eye's passes, no stream: notes the room view over a game of the headset's own (qs_room_over).
static void qrv_over(VkCommandBuffer cb)
{
	if (!qs_pictured() || qs_streaming() || qrv_is_off)
		return;
	pthread_mutex_lock(&qs_cbst_lock);
	const typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	const bool run = e && e->in_run && e->redirect && e->compose && e->own && !e->hud_open && e->idx >= 0 && e->idx < QD_MAX_IMAGES && e->eye >= 0 && e->eye <= 1;
	const VkPipeline pipe = run ? (VkPipeline)e->pipe : VK_NULL_HANDLE;
	const int idx = run ? e->idx : -1, eye = run ? e->eye : 0;
	pthread_mutex_unlock(&qs_cbst_lock);
	const char *name = pipe && !qs_covered(idx, 1u << eye) ? qd_pipeline_name(pipe) : NULL;
	if (name && strncmp(name, "tracked_camera_reprojection", 27) == 0)
		atomic_fetch_or(&qs_room_over[idx], (uint8_t)(1u << eye));
}

//! Before an indexed draw in an eye's passes: true when it was the room view, and went into its own picture.
static bool qrv_draw(VkCommandBuffer cb, uint32_t n, uint32_t ic, uint32_t fi, int32_t vo, uint32_t fin, PFN_vkCmdDrawIndexed next)
{
	if (!qs_scene_w)
		return false;
	if (!qcp_stream_keyed()) {
		qrv_over(cb);
		return false;
	}
	pthread_mutex_lock(&qs_cbst_lock);
	const typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	const bool run = e && e->in_run && e->redirect && e->compose && !e->own && e->part && !e->hud_open && !e->nother && !e->pg_none && e->have_vp &&
	                 e->idx >= 0 && e->idx < QD_MAX_IMAGES && e->eye >= 0 && e->eye <= 1 && e->cur_rp && e->cur_fb;
	const typeof(qs_cbst[0]) s = run ? *e : (typeof(qs_cbst[0])){0};
	pthread_mutex_unlock(&qs_cbst_lock);
	if (!run || qrv_is_off)
		return false;
	const char *name = qd_pipeline_name((VkPipeline)s.pipe);
	const VkPipeline small = name && strncmp(name, "tracked_camera_reprojection", 27) == 0 ? qd_room_small((VkPipeline)s.pipe) : VK_NULL_HANDLE;
	if (!small)
		return false;
	pthread_mutex_lock(&qs_twin_lock);
	struct qd_swapchain *sc = qs_direct_scs[0];
	pthread_mutex_unlock(&qs_twin_lock);
	if (!sc)
		return false;
	pthread_mutex_lock(&qrv.lock);
	const bool ready = qrv_ready_locked(sc);
	const VkFramebuffer fb = ready ? qrv.b[s.idx].fb : VK_NULL_HANDLE;
	const uint32_t w = qrv.w / 2, h = qrv.h;
	if (ready) {
		qrv.drawn[s.idx] |= (uint8_t)(1u << s.eye);
		qrv.used_ns = now_ns();
	}
	pthread_mutex_unlock(&qrv.lock);
	if (!ready)
		return false;
	rm_draw(cb);
	struct device *d = device_of(cb);
	static PFN_vkCmdEndRenderPass end;
	static PFN_vkCmdBeginRenderPass begin;
	static PFN_vkCmdBindPipeline bind;
	static PFN_vkCmdSetViewport viewport;
	static PFN_vkCmdSetScissor scissor;
	if (!end) {
		begin = (PFN_vkCmdBeginRenderPass)d->gdpa(d->handle, "vkCmdBeginRenderPass");
		bind = (PFN_vkCmdBindPipeline)d->gdpa(d->handle, "vkCmdBindPipeline");
		viewport = (PFN_vkCmdSetViewport)d->gdpa(d->handle, "vkCmdSetViewport");
		scissor = (PFN_vkCmdSetScissor)d->gdpa(d->handle, "vkCmdSetScissor");
		end = (PFN_vkCmdEndRenderPass)d->gdpa(d->handle, "vkCmdEndRenderPass");
	}
	end(cb);
	struct rm_cb *c = rm_get(cb);
	if (c && c->cand)
		rm_settle(c); // (as qbd_switch)
	const VkRect2D half = {{(int32_t)((uint32_t)s.eye * w), 0}, {w, h}};
	const VkClearValue black = {.color = {.float32 = {0, 0, 0, 1}}};
	const VkRenderPassBeginInfo mine = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, qrv_pass(d, d->handle), fb, half, 1, &black};
	begin(cb, &mine, VK_SUBPASS_CONTENTS_INLINE);
	const float sx = (float)w / (float)qs_scene_w, sy = (float)h / (float)qs_scene_h;
	const VkViewport v = {(float)half.offset.x + s.vp.x * sx, s.vp.y * sy, s.vp.width * sx, s.vp.height * sy, s.vp.minDepth, s.vp.maxDepth};
	bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, small);
	viewport(cb, 0, 1, &v);
	scissor(cb, 0, 1, &half);
	next(cb, n, ic, fi, vo, fin);
	end(cb);
	const VkRenderPass load = qh_load_rp((VkRenderPass)s.cur_rp);
	const VkRenderPassBeginInfo eyes = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, load, (VkFramebuffer)s.cur_fb, s.area, 0, NULL};
	begin(cb, &eyes, VK_SUBPASS_CONTENTS_INLINE);
	if (c && c->cand)
		c->rp = load;
	// what the next draw finds set, unless it sets its own
	const VkRect2D whole = {{0, 0}, {qs_scene_w, qs_scene_h}}, was = s.scissor.extent.width ? s.scissor : whole;
	bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, qd_plain_pipeline(qd_room_pipeline((VkPipeline)s.pipe)));
	viewport(cb, 0, 1, &s.vp);
	scissor(cb, 0, 1, &was);
	return true;
}

//! qs_mon_present, sc->mutex held, after the stream's own: where image idx's frame has its room view. The buffers go first, once.
static void qrv_frame_locked(struct qd_swapchain *sc, uint32_t idx, struct q1d_stream *st)
{
	pthread_mutex_lock(&qrv.lock);
	if ((qrv.made || (qrv.running && qrv.done)) && now_ns() - qrv.used_ns > 10000000000ull)
		qrv_free_locked(sc);
	if (idx < QD_MAX_IMAGES && qrv.made && qrv.drawn[idx] && st->buf >= 0) {
		bool ok = true;
		if (qrv.sent_sock != sc->mon_sock + 1) {
			for (uint32_t k = 0; k < QD_MAX_IMAGES && ok; k++) {
				struct q1d_msg m;
				memset(&m, 0, sizeof(m));
				m.type = Q1D_BUFFER;
				m.index = Q1D_ROOM_BUFS_AT + k;
				m.half = Q1D_STREAM_HALF;
				m.width = qrv.w;
				m.height = qrv.h;
				m.stride_px = qrv.b[k].stride_px;
				m.ubwc = qrv.b[k].ubwc;
				m.stream.buf = -1;
				ok = send(sc->mon_sock, &m, sizeof(m), MSG_NOSIGNAL) == (ssize_t)sizeof(m) && qs_ahb.send_handle(qrv.b[k].ahb, sc->mon_sock) == 0;
			}
			qrv.sent_sock = ok ? sc->mon_sock + 1 : 0;
		}
		for (int h = 0; h < 2 && ok; h++)
			if (qrv.drawn[idx] & (1u << h))
				st->half[h].room = 1u + Q1D_ROOM_BUFS_AT + idx;
	}
	pthread_mutex_unlock(&qrv.lock);
}
