// quest1_backdrop: the surroundings of SteamVR's home (sky, aurora, floor) drawn less often than its frames (included by
// quest1_scanout_cmds.c, after quest1_hud.c; vrcompositor, scene mode, no Steam Link VR).
//
// They were 4.6 of the 6.7 ms of GPU of a frame of vrcompositor's (2026-12-24, by shader): drawn again 72 to 104 times a second, though
// but for the head's turn, which Monado corrects anyway, they hardly change from one frame to the next. At 104 Hz the frame then took
// all there is and Steam's pages, which come last, got 45 ms of GPU a second instead of 290 at 72 Hz.
//
// Now each eye's are drawn into a buffer of their own, two an eye, and shown for two frames (quest1_backdrop.h says when they are drawn
// again: sooner when the head moves, and into the frame as SteamVR does when it moves fast). The frame's own buffer then holds what is
// drawn over them alone, on nothing, and Monado puts the two together in the pass it runs anyway, as it does with Steam Link VR's picture
// (Q1D_FRAME's stream; quest1_compose.c): each is sampled once, at its full size, so nothing gets softer. The older drawing is turned to
// the frame's camera exactly (qbd_map); what the head moved since shows on the floor under the eye by 1.5 pixels at most.
//
// They can be told apart because vrcompositor draws them first in an eye, with fragment shaders of their own (qbd_is_backdrop) and no
// depth written: what comes after does not depend on them. Where the rest is drawn is worked out from its uniforms and its mesh
// (qbd_rect): Monado reads the frame's buffer there only. A draw that is not understood counts as covering everything: the picture is
// right all the same, it only costs more. "nobackdrop" in /tmp/quest1-layer turns it off (read once a second).

#include "quest1_backdrop.h"

#define QBD_BUFS 2 // an eye

static const char *qd_pipeline_name(VkPipeline p);                         // quest1_compat_pipelines.c
static bool qd_pipeline_mesh(VkPipeline p, uint32_t *stride, bool *curved); // (the same)

// --- the box each vertex buffer's positions lie in, from what fills it ------------------------------------------------

#define QBM_BUFS 512
static struct qbm
{
	uint64_t b;
	VkDeviceSize size;
	bool known;
	bool flat;   //!< read as vertices of 20 bytes, their texture coordinates go with x and y alone:
	float uv[4]; //!< ... uv[0] + uv[1] * x, uv[2] + uv[3] * y
	float lo[2][3], hi[2][3]; //!< read as vertices of 20 and of 32 bytes, their position first (vrcompositor's two kinds)
} qbm_bufs[QBM_BUFS];
static pthread_mutex_t qbm_lock = PTHREAD_MUTEX_INITIALIZER;

//! Under qbm_lock.
static struct qbm *qbm_find(uint64_t b)
{
	unsigned i = (unsigned)((b >> 4) * 2654435761u) % QBM_BUFS;
	for (unsigned k = 0; k < QBM_BUFS && qbm_bufs[i].b; k++, i = (i + 1) % QBM_BUFS)
		if (qbm_bufs[i].b == b)
			return &qbm_bufs[i];
	return NULL;
}

//! vkDestroyBuffer. Those put after it move up, so that they are still found. Until 2026-12-24 a destroyed one kept its place: after 512 of
//! them no new one was known any more, and each draw counted as covering everything (slower with the dashboard) until SteamVR restarted.
static void qbm_forget(uint64_t b)
{
	pthread_mutex_lock(&qbm_lock);
	struct qbm *m = b ? qbm_find(b) : NULL;
	if (m) {
		unsigned free_at = (unsigned)(m - qbm_bufs), i = free_at;
		for (unsigned k = 1; k < QBM_BUFS; k++) {
			i = (i + 1) % QBM_BUFS;
			if (!qbm_bufs[i].b)
				break;
			const unsigned home = (unsigned)((qbm_bufs[i].b >> 4) * 2654435761u) % QBM_BUFS;
			if ((i - home) % QBM_BUFS >= (i - free_at) % QBM_BUFS) {
				qbm_bufs[free_at] = qbm_bufs[i];
				free_at = i;
			}
		}
		qbm_bufs[free_at].b = 0;
	}
	pthread_mutex_unlock(&qbm_lock);
}

//! vkCreateBuffer
static void qbm_note_buffer(VkBuffer b, const VkBufferCreateInfo *ci)
{
	if (!qs_scene_w || !(ci->usage & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT))
		return;
	pthread_mutex_lock(&qbm_lock);
	unsigned i = (unsigned)(((uint64_t)b >> 4) * 2654435761u) % QBM_BUFS, k = 0;
	while (k < QBM_BUFS && qbm_bufs[i].b && qbm_bufs[i].b != (uint64_t)b)
		i = (i + 1) % QBM_BUFS, k++;
	if (k < QBM_BUFS)
		qbm_bufs[i] = (struct qbm){.b = (uint64_t)b, .size = ci->size};
	pthread_mutex_unlock(&qbm_lock);
}

//! Whether the texture coordinates of vertices of 20 bytes in the box lo..hi are uv[0] + uv[1] * x and uv[2] + uv[3] * y
static bool qbm_uv(const void *data, VkDeviceSize size, const float *lo, const float *hi, float uv[4])
{
	float at[2][2] = {{0}}, v[5];
	const VkDeviceSize n = size / 20;
	if (n < 4 || n > 4096 || size % 20 || !(hi[0] > lo[0]) || !(hi[1] > lo[1]) || lo[2] != 0 || hi[2] != 0)
		return false;
	for (int pass = 0; pass < 2; pass++) {
		for (VkDeviceSize i = 0; i < n; i++) {
			memcpy(v, (const uint8_t *)data + i * 20, sizeof(v));
			for (int k = 0; k < 2; k++) {
				if (!pass) {
					if (v[k] == lo[k])
						at[k][0] = v[3 + k];
					if (v[k] == hi[k])
						at[k][1] = v[3 + k];
				} else if (!(fabsf(uv[2 * k] + uv[2 * k + 1] * v[k] - v[3 + k]) < 1e-3f)) {
					return false;
				}
			}
		}
		for (int k = 0; k < 2 && !pass; k++) {
			uv[2 * k + 1] = (at[k][1] - at[k][0]) / (hi[k] - lo[k]);
			uv[2 * k] = at[k][0] - uv[2 * k + 1] * lo[k];
		}
	}
	return uv[1] != 0 && uv[3] != 0;
}

//! The buffer gets `data` (NULL: something the layer does not see) at `off`.
static void qbm_write(VkBuffer b, VkDeviceSize off, VkDeviceSize size, const void *data)
{
	if (!qs_scene_w)
		return;
	pthread_mutex_lock(&qbm_lock);
	struct qbm *m = qbm_find((uint64_t)b);
	if (m) {
		m->known = data && off == 0 && size >= 20;
		for (int s = 0; s < 2 && m->known; s++) {
			const VkDeviceSize stride = s ? 32 : 20;
			float *lo = m->lo[s], *hi = m->hi[s];
			lo[0] = lo[1] = lo[2] = 1e9f;
			hi[0] = hi[1] = hi[2] = -1e9f;
			for (VkDeviceSize o = 0; o + 12 <= size; o += stride) {
				float p[3];
				memcpy(p, (const uint8_t *)data + o, sizeof(p));
				for (int i = 0; i < 3; i++) {
					lo[i] = fminf(lo[i], p[i]);
					hi[i] = fmaxf(hi[i], p[i]);
				}
			}
		}
		m->flat = m->known && qbm_uv(data, size, m->lo[0], m->hi[0], m->uv);
	}
	pthread_mutex_unlock(&qbm_lock);
}

// --- the buffers ------------------------------------------------------------------------------------------------------

static struct
{
	pthread_mutex_t lock;
	struct
	{
		AHardwareBuffer *ahb;
		VkImage img;
		VkDeviceMemory mem;
		int fd;
		uint32_t stride_px;
		bool ubwc;
		struct qbd_cam cam; //!< what it was drawn with
	} b[2][QBD_BUFS];
	bool made, running;
	bool done;                    //!< the thread has nothing more to do that takes the lock
	uint64_t failed_ns;           //!< when making them failed, 0: not
	pthread_t thread;
	int sent_sock;                //!< they were handed to Monado on socket sent_sock - 1
	uint64_t used_ns;             //!< the last frame that showed one
	struct q1d_stream_half half[QD_MAX_IMAGES][2]; //!< of each image's frame, for Monado (own_buf 0: none)
	struct
	{
		int cur;                  //!< the buffer that holds the newest ones, -1 none
		unsigned age;             //!< frames since
		bool seen, seen_before;   //!< drawn in this frame's passes, in the last one's
		bool mixed;               //!< drawn again after something else: not taken apart for a while
		uint64_t mixed_ns;
		struct qbd_cam last, before; //!< the camera of the last frame, of the one before it
		unsigned ncams;
		uint64_t start_ns;        //!< when the last frame's passes began, and the time between two (qbd_every)
		float every;
		float area;               //!< how much of the eye this frame's own draws cover so far (qbd_cover_area)
		struct qbd_full full;     //!< too much, in the last frames
	} eye[2];
	bool drew_other;              //!< the eye before this one drew its own again
	_Atomic unsigned n_frame, n_draw, n_keep, n_all, n_full;
} qbd = {PTHREAD_MUTEX_INITIALIZER, .eye = {{.cur = -1}, {.cur = -1}}};

static _Atomic bool qer_is_off, qpg_is_off, qsl_is_off;
struct q1d_page_half;
static void qpg_ahead(VkCommandBuffer cb, const typeof(qs_cbst[0]) *s, const struct q1_page_other *o, struct qer_cells *gone);
static bool qpg_cut(VkCommandBuffer cb, const typeof(qs_cbst[0]) *s, const struct q1_page_other *o, bool indexed, const float *mesh, bool curved,
                    struct q1d_page_half *p, struct qer_cells *gone); // quest1_pagecut.c
static void qpg_depth(const float *u, const float lo[3], const float hi[3], struct q1_page_other *o);
static void qpg_stats(void);
static void qw_stats(void); // quest1_walls.c
static void qk_stats(void); // quest1_ctrls.c
static _Atomic bool qk_is_off;  // (the same)
static void qk_other(VkCommandBuffer cb, int eye, const float rect[4], float near, VkPipeline pipe);
static _Atomic bool qrv_is_off; // quest1_roomview.c
static bool qbd_off(void)
{
	static _Atomic uint64_t checked;
	static _Atomic bool off;
	uint64_t t = now_ns();
	if (t - checked > 1000000000ull) {
		checked = t;
		char b[64] = {0};
		FILE *f = fopen("/tmp/quest1-layer", "r");
		if (f) {
			b[fread(b, 1, sizeof(b) - 1, f)] = 0;
			fclose(f);
		}
		off = strstr(b, "nobackdrop") != NULL;
		qer_is_off = strstr(b, "wholeeye") != NULL;
		qpg_is_off = strstr(b, "drawpage") != NULL;
		qrv_is_off = strstr(b, "fullroom") != NULL;
		qk_is_off = strstr(b, "drawctrls") != NULL;
		qsl_is_off = strstr(b, "wholelight") != NULL;
	}
	return off;
}
static bool qer_off(void)
{
	qbd_off();
	return qer_is_off;
}

//! The thread that makes the buffers, once, as qh_make does those of the head-locked overlays
static void *qbd_make(void *arg)
{
	struct qd_swapchain *sc = arg;
	const struct sched_param normal = {.sched_priority = 0};
	pthread_setschedparam(pthread_self(), SCHED_OTHER, &normal);
	pthread_setname_np(pthread_self(), "q1 backdrop");
	VkFormat formats[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB};
	VkImageFormatListCreateInfo fl = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO, NULL, 2, formats};
	VkExternalMemoryImageCreateInfo emi = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, &fl};
	emi.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
	VkImageCreateInfo ici = sc->ici; // as the eyes' buffers (qs_create_images)
	ici.pNext = &emi;
	ici.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
	ici.format = VK_FORMAT_R8G8B8A8_UNORM;
	ici.extent.width = qs_scene_w;
	ici.extent.height = qs_scene_h;
	ici.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	VkResult r = VK_SUCCESS;
	for (int e = 0; e < 2; e++)
		for (int k = 0; k < QBD_BUFS && r == VK_SUCCESS; k++) {
			qbd.b[e][k].fd = -1;
			r = qs_import(sc, &ici, &qbd.b[e][k].ahb, &qbd.b[e][k].img, &qbd.b[e][k].mem, &qbd.b[e][k].fd, &qbd.b[e][k].stride_px,
			              &qbd.b[e][k].ubwc);
		}
	pthread_mutex_lock(&qbd.lock);
	qbd.used_ns = now_ns();
	qbd.made = r == VK_SUCCESS;
	qbd.failed_ns = r == VK_SUCCESS ? 0 : now_ns(); // (what was made goes with the next frame: qbd_end)
	qbd.done = true;
	pthread_mutex_unlock(&qbd.lock);
	LOG("backdrop: %d buffers %ux%u for the surroundings (%s): %d\n", 2 * QBD_BUFS, qs_scene_w, qs_scene_h,
	    qbd.b[0][0].ubwc ? "UBWC" : "linear", r);
	return NULL;
}

//! Whether the buffers are there; asks for them the first time (render thread). Call with qbd.lock held.
static bool qbd_ready_locked(struct qd_swapchain *sc)
{
	if (qbd.made) {
		qbd.used_ns = now_ns();
		return true;
	}
	// tried again after a while (as QH_AGAIN_NS): the surroundings were drawn anew each frame until SteamVR's next start
	if (!qbd.running && (!qbd.failed_ns || now_ns() - qbd.failed_ns > QH_AGAIN_NS)) {
		qbd.done = false;
		qbd.running = pthread_create(&qbd.thread, NULL, qbd_make, sc) == 0;
		qbd.failed_ns = qbd.running ? 0 : now_ns();
	}
	return false;
}

//! All of it goes: with the swapchain, or when nothing used it for QBD_IDLE_NS (a game, a stream), from the thread that presents. Call
//! with qbd.lock held; no frame being recorded or shown has one of them then.
#define QBD_IDLE_NS 10000000000ull
static void qbd_free_locked(struct qd_swapchain *sc)
{
	if (qbd.running && !qbd.done) { // it still needs the lock: the swapchain went as they were being made
		pthread_mutex_unlock(&qbd.lock);
		pthread_join(qbd.thread, NULL);
		pthread_mutex_lock(&qbd.lock);
	} else if (qbd.running) {
		pthread_join(qbd.thread, NULL);
	}
	qbd.running = false;
	for (int e = 0; e < 2; e++)
		for (int k = 0; k < QBD_BUFS; k++) {
			if (qbd.sent_sock && qbd.sent_sock == sc->mon_sock + 1) {
				struct q1d_msg m;
				memset(&m, 0, sizeof(m));
				m.type = Q1D_BUFFER;
				m.index = Q1D_LINK_BUFS + (uint32_t)(e * QBD_BUFS + k);
				m.half = Q1D_STREAM_HALF;
				m.stream.buf = -1;
				send(sc->mon_sock, &m, sizeof(m), MSG_NOSIGNAL);
			}
			if (qbd.b[e][k].img) {
				qs_scene_twins_free(sc, qbd.b[e][k].img);
				sc->DestroyImage(sc->device, qbd.b[e][k].img, NULL);
			}
			if (qbd.b[e][k].mem)
				sc->FreeMemory(sc->device, qbd.b[e][k].mem, NULL);
			if (qbd.b[e][k].ahb)
				qs_ahb.release(qbd.b[e][k].ahb);
			memset(&qbd.b[e][k], 0, sizeof(qbd.b[e][k]));
		}
	memset(qbd.half, 0, sizeof(qbd.half));
	memset(qbd.eye, 0, sizeof(qbd.eye));
	qbd.eye[0].cur = qbd.eye[1].cur = -1;
	qbd.made = false;
	qbd.sent_sock = 0;
}

//! Swapchain image idx gets a new frame, or Monado no longer reads the one it had.
static void qbd_reserved(int idx)
{
	if (idx < 0 || idx >= QD_MAX_IMAGES)
		return;
	pthread_mutex_lock(&qbd.lock);
	memset(qbd.half[idx], 0, sizeof(qbd.half[idx]));
	pthread_mutex_unlock(&qbd.lock);
}

//! A new connection to Monado: the buffers go to it again.
static void qbd_mon_connected(void)
{
	pthread_mutex_lock(&qbd.lock);
	qbd.sent_sock = 0;
	pthread_mutex_unlock(&qbd.lock);
}

//! Call with qbd.lock held: a buffer of eye e that no frame shows and that is not the newest, -1 if none.
static int qbd_free_buf_locked(int e)
{
	for (int k = 0; k < QBD_BUFS; k++) {
		bool used = k == qbd.eye[e].cur;
		for (int i = 0; i < QD_MAX_IMAGES && !used; i++)
			used = qbd.half[i][e].own_buf == 1u + Q1D_LINK_BUFS + (uint32_t)(e * QBD_BUFS + k);
		if (!used)
			return k;
	}
	return -1;
}

// --- recording --------------------------------------------------------------------------------------------------------

//! An eye's passes begin, into the frame's buffer of image idx (render thread): what becomes of its surroundings, and the buffer of
//! QBD_DRAW in *buf.
static enum qbd_mode qbd_eye_start(struct qd_swapchain *sc, int idx, int e, bool first, int *buf)
{
	*buf = -1;
	if (!sc || idx < 0 || idx >= QD_MAX_IMAGES || e < 0 || e > 1 || qbd_off())
		return QBD_FRAME;
	pthread_mutex_lock(&sc->mutex);
	const bool monado = sc->mon_sock >= 0;
	pthread_mutex_unlock(&sc->mutex);
	pthread_mutex_lock(&qbd.lock);
	typeof(qbd.eye[0]) *y = &qbd.eye[e];
	const uint64_t t = now_ns();
	if (y->mixed && t - y->mixed_ns > QBD_IDLE_NS)
		y->mixed = false;
	y->seen_before = y->seen;
	y->seen = false;
	y->age++;
	y->every = qbd_every(y->every, t - y->start_ns);
	y->start_ns = t;
	const bool full = qbd_full(&y->full, y->area, t);
	y->area = 0;
	atomic_fetch_add(&qbd.n_full, full);
	if (first)
		qbd.drew_other = false;
	enum qbd_mode m = QBD_FRAME;
	if (monado && y->seen_before && !y->mixed && !full && y->ncams >= 2 && qbd_ready_locked(sc)) {
		struct qbd_state s = {.have = y->cur >= 0, .age = y->age, .other_draws = qbd.drew_other};
		*buf = qbd_free_buf_locked(e);
		s.freebuf = *buf >= 0;
		qbd_moved(&y->before, &y->last, (float)qs_scene_h, &s.step_px, &s.step_deg);
		if (s.have)
			qbd_moved(&qbd.b[e][y->cur].cam, &y->last, (float)qs_scene_h, &s.px, &s.deg);
		const float pace = qbd_pace(y->every, qd_period_ns());
		s.step_px *= pace, s.step_deg *= pace, s.px *= pace, s.deg *= pace;
		m = qbd_decide(&s);
		qbd.drew_other |= m == QBD_DRAW;
	}
	if (m == QBD_FRAME)
		y->cur = -1; // (what is in the buffers gets old)
	atomic_fetch_add(m == QBD_FRAME ? &qbd.n_frame : m == QBD_DRAW ? &qbd.n_draw : &qbd.n_keep, 1);
	pthread_mutex_unlock(&qbd.lock);
	return m;
}

//! Out of the open render pass of cb and into one that keeps what `fb` holds.
static void qbd_switch(VkCommandBuffer cb, VkRenderPass rp, VkFramebuffer fb, VkRect2D area, bool back)
{
	struct device *d = device_of(cb);
	static PFN_vkCmdEndRenderPass end;
	static PFN_vkCmdBeginRenderPass begin;
	if (!end) {
		end = (PFN_vkCmdEndRenderPass)d->gdpa(d->handle, "vkCmdEndRenderPass");
		begin = (PFN_vkCmdBeginRenderPass)d->gdpa(d->handle, "vkCmdBeginRenderPass");
	}
	end(cb);
	struct rm_cb *c = rm_get(cb);
	if (c && c->cand)
		rm_settle(c); // the uniform updates it absorbed go to their buffers: the draws read them there
	const VkRenderPass load = qh_load_rp(rp);
	VkRenderPassBeginInfo bi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, load, fb, area, 0, NULL};
	begin(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
	if (back && c && c->cand)
		c->rp = load; // as after a split (rm_split): the passes after it continue this one
}

//! Into the surroundings' buffer; the first time in an eye it is cleared, as SteamVR clears its own.
static bool qbd_enter(VkCommandBuffer cb)
{
	pthread_mutex_lock(&qs_cbst_lock);
	typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	const bool ok = e && e->bd_mode == QBD_DRAW && !e->bd_open && e->app_fb && e->cur_rp;
	const typeof(qs_cbst[0]) s = ok ? *e : (typeof(qs_cbst[0])){0};
	pthread_mutex_unlock(&qs_cbst_lock);
	if (!ok)
		return false;
	VkFramebuffer fb = qs_scene_twin(device_of(cb)->handle, (VkFramebuffer)s.app_fb, qbd.b[s.eye][s.bd_buf].img);
	if (!fb)
		return false;
	qbd_switch(cb, (VkRenderPass)s.cur_rp, fb, s.area, false);
	if (!s.bd_cleared) {
		if (s.part) // (the frame's pass did not clear its depth)
			qer_draw(cb, s.idx, s.eye, NULL, false);
		static PFN_vkCmdClearAttachments clear;
		if (!clear)
			clear = (PFN_vkCmdClearAttachments)device_of(cb)->gdpa(device_of(cb)->handle, "vkCmdClearAttachments");
		VkClearAttachment ca = {VK_IMAGE_ASPECT_COLOR_BIT, 0, {.color = {.float32 = {0, 0, 0, 1}}}};
		VkClearRect cr = {s.area, 0, 1};
		clear(cb, 1, &ca, 1, &cr);
	}
	pthread_mutex_lock(&qs_cbst_lock);
	e = qs_cbst_get(cb, false);
	if (e)
		e->bd_open = e->bd_cleared = true;
	pthread_mutex_unlock(&qs_cbst_lock);
	return true;
}

//! Before a draw of n indices or vertices. What it is for: QBD_IS_OVER: the frame's own; QBD_IS_BACK: the surroundings', into the pass
//! that is open now; QBD_IS_LEFT_OUT: the surroundings', not drawn.
static void qbd_covers_all(VkCommandBuffer cb);
static enum qbd_is qbd_before_draw(VkCommandBuffer cb, uint32_t n)
{
	if (!qs_scene_w)
		return QBD_IS_OVER;
	pthread_mutex_lock(&qs_cbst_lock);
	typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	const bool run = e && e->in_run && e->redirect && e->eye >= 0 && e->eye <= 1 && e->idx >= 0;
	const typeof(qs_cbst[0]) s = run ? *e : (typeof(qs_cbst[0])){0};
	pthread_mutex_unlock(&qs_cbst_lock);
	if (!run)
		return QBD_IS_OVER;
	const enum qbd_is wall = s.walls && !s.compose ? qbd_wall(s.bd_seen, s.bd_mode) : QBD_IS_OVER;
	if (wall == QBD_IS_LEFT_OUT)
		return wall;
	if (wall == QBD_IS_BACK) {
		qh_leave(cb);
		if (s.bd_open || qbd_enter(cb))
			return wall;
	}
	const bool back = qbd_is_backdrop(qd_pipeline_name((VkPipeline)s.pipe));
	if (back && !s.bd_over) {
		if (!s.bd_seen) { // the eye's first: the frame's camera, and the picture of it that Monado gets
			struct qbd_cam cam;
			const bool ok = s.have_u && qbd_cam_from(&cam, s.u);
			pthread_mutex_lock(&qbd.lock);
			typeof(qbd.eye[0]) *y = &qbd.eye[s.eye];
			y->seen = ok;
			if (ok) {
				y->before = y->ncams ? y->last : cam;
				y->last = cam;
				y->ncams += y->ncams < 2;
			}
			struct q1d_stream_half *h = &qbd.half[s.idx][s.eye];
			memset(h, 0, sizeof(*h)); // (drawn into the frame: its cover is worked out all the same, for the next one)
			if (ok && s.bd_mode != QBD_FRAME) {
				const int k = s.bd_mode == QBD_DRAW ? s.bd_buf : y->cur;
				if (s.bd_mode == QBD_DRAW) {
					qbd.b[s.eye][k].cam = cam;
					y->cur = k;
					y->age = 0;
				}
				h->own_buf = 1u + Q1D_LINK_BUFS + (uint32_t)(s.eye * QBD_BUFS + k);
				qbd_map(&cam, &qbd.b[s.eye][k].cam, h->h);
				h->uv[2] = h->uv[3] = 1;
				h->inside[0] = h->inside[1] = h->inside[2] = h->inside[3] = 0.5f;
			}
			pthread_mutex_unlock(&qbd.lock);
			pthread_mutex_lock(&qs_cbst_lock);
			e = qs_cbst_get(cb, false);
			if (e) {
				e->bd_seen = true;
				if (!ok) // (not SteamVR 2.19's uniforms: drawn into the frame, over a clear that has no alpha; Monado reads none)
					e->bd_mode = QBD_FRAME;
			}
			pthread_mutex_unlock(&qs_cbst_lock);
			if (!ok) {
				qbd_covers_all(cb);
				return QBD_IS_BACK;
			}
		}
		if (s.bd_mode == QBD_KEEP)
			return QBD_IS_LEFT_OUT;
		if (s.bd_mode == QBD_DRAW && !s.bd_open)
			qbd_enter(cb);
		else if (s.bd_mode == QBD_FRAME && s.part) // (over a stream's picture)
			qbd_covers_all(cb);
		return QBD_IS_BACK;
	}
	if (!s.bd_over || s.bd_open) { // (after the walls it is open again)
		pthread_mutex_lock(&qs_cbst_lock);
		e = qs_cbst_get(cb, false);
		if (e) {
			e->bd_over = true;
			e->bd_open = false;
		}
		pthread_mutex_unlock(&qs_cbst_lock);
		if (s.bd_open)
			qbd_switch(cb, (VkRenderPass)s.cur_rp, (VkFramebuffer)s.cur_fb, s.area, true);
	}
	if (back) {
		pthread_mutex_lock(&qbd.lock);
		if (!qbd.eye[s.eye].mixed)
			LOG("backdrop: the surroundings are drawn after something else: left in the frame for a while\n");
		qbd.eye[s.eye].mixed = true;
		qbd.eye[s.eye].mixed_ns = now_ns();
		pthread_mutex_unlock(&qbd.lock);
	}
	(void)n;
	return QBD_IS_OVER;
}

//! A panel's part that is not drawn, in pixels of the eye (quest1_pagecut.c's four scissors)
static struct qhr qpg_hole(const struct q1d_page_half *p);

//! The cells of the eye that a draw covers with the uniforms u: its mesh in the box lo..hi, `rect` around it
static struct qer_cells qbd_cells(const float *u, const float lo[3], const float hi[3], const float rect[4])
{
	const int w = (int)qs_scene_w, h = (int)qs_scene_h;
	struct qer_cells c = qer_none();
	float edge[QBD_EDGES][4];
	const unsigned n = qbd_outline(u, lo, hi, w, h, edge);
	if (n)
		qer_add_outline(&c, (const float(*)[4])edge, n, 4, w, h); // (its smoothed edges)
	else
		qer_add(&c, qhr_quad(rect, w, h), w, h);
	return c;
}

//! After what a draw of the frame's own needed was made ready (it was not a head-locked overlay, drawn apart): the part of the eye it
//! covers. `indexed`: it is a vkCmdDrawIndexed, which can be made in parts (qpg_draw).
static void qbd_covers(VkCommandBuffer cb, uint32_t n, bool indexed)
{
	pthread_mutex_lock(&qs_cbst_lock);
	const typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	const bool run = e && e->in_run && e->redirect && (e->bd_seen || e->compose) && e->idx >= 0 && e->idx < QD_MAX_IMAGES &&
	                 e->eye >= 0 && e->eye <= 1;
	const typeof(qs_cbst[0]) s = run ? *e : (typeof(qs_cbst[0])){0};
	pthread_mutex_unlock(&qs_cbst_lock);
	if (!run || (s.walls && !s.compose && s.bd_mode == QBD_FRAME))
		return; // (the walls, in the frame for now: they go with the surroundings as soon as those have their own buffer again, qbd_wall)
	uint32_t stride = 0;
	float mesh[4];
	bool flat = false;
	bool curved = false, known = s.have_u && qd_pipeline_mesh((VkPipeline)s.pipe, &stride, &curved) && s.vb_off == 0;
	float lo[3], hi[3], rect[4];
	if (known) {
		pthread_mutex_lock(&qbm_lock);
		const struct qbm *m = qbm_find(s.vb);
		known = m && m->known;
		if (known) {
			memcpy(lo, m->lo[stride == 32], sizeof(lo));
			memcpy(hi, m->hi[stride == 32], sizeof(hi));
			flat = stride == 20 && m->flat;
			memcpy(mesh, m->uv, sizeof(mesh));
		}
		pthread_mutex_unlock(&qbm_lock);
	}
	if (known && curved)
		qbd_bend(s.u, lo, hi);
	bool covers = true;
	if (known) {
		covers = qbd_rect(s.u, lo, hi, rect);
		const float m = 0.004f; // its antialiased edges, and the taps that still reach in
		rect[0] -= m, rect[1] -= m, rect[2] += m, rect[3] += m;
	}
	// the room view (the cameras' picture): all of the eye, behind everything
	const char *name = known ? NULL : qd_pipeline_name((VkPipeline)s.pipe);
	const bool room = name && strncmp(name, "tracked_camera_reprojection", 27) == 0;
	if (room) {
		rect[0] = rect[1] = 0, rect[2] = rect[3] = 1;
		known = true;
	}
	if (qs_trace_left > 0 && known && covers)
		LOG("trace: over the surroundings of eye %d: %.2f %.2f to %.2f %.2f\n", s.eye, rect[0], rect[1], rect[2], rect[3]);
	struct q1d_page_half page;
	struct q1_page_other o = {{0}, 0, 0};
	if (known && covers) {
		memcpy(o.rect, rect, sizeof(o.rect));
		if (room)
			o.mid = o.near = 1e6f;
		else
			qpg_depth(s.u, lo, hi, &o);
		if (s.compose && !s.own && !room)
			qk_other(cb, s.eye, rect, o.near, (VkPipeline)s.pipe);
	}
	// a panel that Monado reads itself, but for its edges; or what is behind it, but for what the panel hides
	typeof(qs_cbst[0]) ahead = s;
	struct qer_cells gone = qer_none(); // (where the panel hid something that was drawn: transparent again)
	if (known && covers && !room) {
		qpg_ahead(cb, &s, &o, &gone);
		pthread_mutex_lock(&qs_cbst_lock);
		if ((e = qs_cbst_get(cb, false))) {
			memcpy(ahead.pg_ahead, e->pg_ahead, sizeof(ahead.pg_ahead));
			ahead.pg_nahead = e->pg_nahead;
		}
		pthread_mutex_unlock(&qs_cbst_lock);
	}
	const bool cut = (covers || !known) && qpg_cut(cb, &ahead, known ? &o : NULL, indexed, flat ? mesh : NULL, curved, &page, &gone);
	struct qer_cells cells = qer_none();
	if (known && covers) {
		if (room)
			qer_add(&cells, (struct qhr){0, 0, (int)qs_scene_w, (int)qs_scene_h}, (int)qs_scene_w, (int)qs_scene_h);
		else
			cells = qbd_cells(s.u, lo, hi, rect);
		if (cut)
			qer_out_of(&cells, qpg_hole(&page), (int)qs_scene_w, (int)qs_scene_h);
	}
	if (s.part && (covers || !known))
		qer_draw(cb, s.idx, s.eye, known ? &cells : NULL, true);
	pthread_mutex_t *lock = s.compose ? &qer.lock : &qbd.lock;
	pthread_mutex_lock(lock);
	struct q1d_stream_half *h = s.compose ? &qer.over[s.idx][s.eye] : &qbd.half[s.idx][s.eye];
	if (!known) {
		h->ncover = Q1D_COVER_ALL;
		atomic_fetch_add(&qbd.n_all, 1);
		static int logged;
		if (logged++ < 12)
			LOG("backdrop: a draw of %u (%s) whose place is not known (uniforms %d, stride %u, vertices at +%llu): it covers all\n", n,
			    qd_pipeline_name((VkPipeline)s.pipe) ? qd_pipeline_name((VkPipeline)s.pipe) : "?", s.have_u, stride,
			    (unsigned long long)s.vb_off);
	} else if (covers) {
		for (int y = 0; y < Q1D_CELL_ROWS && h->ncover != Q1D_COVER_ALL; y++)
			h->cells[y] &= ~gone.row[y];
		qbd_cover(h, cells.row);
	}
	if (!s.compose)
		qbd.eye[s.eye].area = qbd_cover_area(h, (int)qs_scene_w, (int)qs_scene_h);
	pthread_mutex_unlock(lock);
}

static void qpg_hold(void); // quest1_pagecut.c

//! Before a clear of the app's in an eye's pass: it may be anywhere.
static void qbd_covers_all(VkCommandBuffer cb)
{
	if (!qs_scene_w)
		return;
	pthread_mutex_lock(&qs_cbst_lock);
	const typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	const bool run = e && e->in_run && e->redirect && (e->bd_seen || e->compose) && e->idx >= 0 && e->idx < QD_MAX_IMAGES &&
	                 e->eye >= 0 && e->eye <= 1;
	const typeof(qs_cbst[0]) s = run ? *e : (typeof(qs_cbst[0])){0};
	pthread_mutex_unlock(&qs_cbst_lock);
	if (!run)
		return;
	pthread_mutex_lock(&qs_cbst_lock);
	typeof(qs_cbst[0]) *w = qs_cbst_get(cb, false);
	if (w)
		w->pg_none = true; // (it may lie behind a panel that Monado would show: quest1_pagecut.c)
	pthread_mutex_unlock(&qs_cbst_lock);
	if (s.pg_place || s.pg_would)
		qpg_hold();
	if (s.part)
		qer_draw(cb, s.idx, s.eye, NULL, true);
	pthread_mutex_t *lock = s.compose ? &qer.lock : &qbd.lock;
	pthread_mutex_lock(lock);
	(s.compose ? &qer.over[s.idx][s.eye] : &qbd.half[s.idx][s.eye])->ncover = Q1D_COVER_ALL;
	pthread_mutex_unlock(lock);
}

//! Before a draw whose counts are the GPU's: false when it is not to be made.
static bool qbd_indirect(VkCommandBuffer cb)
{
	const enum qbd_is is = qbd_before_draw(cb, 0);
	if (is == QBD_IS_LEFT_OUT)
		return false;
	qh_leave(cb);
	if (is == QBD_IS_OVER)
		qbd_covers(cb, 0, false);
	return true;
}

//! vkCmdUpdateBuffer: the next draw's uniforms (its first 48 floats: the model, the view, the projection)
static void qbd_note_update(VkCommandBuffer cb, VkDeviceSize size, const void *data)
{
	if (!qs_scene_w || size != QH_UBO_SIZE)
		return;
	pthread_mutex_lock(&qs_cbst_lock);
	typeof(qs_cbst[0]) *e = qs_cbst_get(cb, true);
	memcpy(e->u, data, sizeof(e->u));
	e->have_u = true;
	pthread_mutex_unlock(&qs_cbst_lock);
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdBindVertexBuffers(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkBuffer *b,
                                                         const VkDeviceSize *off)
{
	static PFN_vkCmdBindVertexBuffers next;
	if (!next)
		next = (PFN_vkCmdBindVertexBuffers)device_of(cb)->gdpa(device_of(cb)->handle, "vkCmdBindVertexBuffers");
	if (qs_scene_w && first == 0 && n) {
		pthread_mutex_lock(&qs_cbst_lock);
		typeof(qs_cbst[0]) *e = qs_cbst_get(cb, true);
		e->vb = (uint64_t)b[0];
		e->vb_off = off[0];
		pthread_mutex_unlock(&qs_cbst_lock);
	}
	next(cb, first, n, b, off);
}

// --- to Monado --------------------------------------------------------------------------------------------------------

//! qs_mon_present, sc->mutex held: image idx's frame's surroundings, for its Q1D_FRAME (the buffers go first, once). Leaves `out` alone
//! when it has none.
static void qbd_frame_locked(struct qd_swapchain *sc, uint32_t idx, struct q1d_stream *out)
{
	if (idx >= QD_MAX_IMAGES)
		return;
	pthread_mutex_lock(&qbd.lock);
	const struct q1d_stream_half *h = qbd.half[idx];
	bool any = h[0].own_buf || h[1].own_buf;
	if (any && qbd.sent_sock != sc->mon_sock + 1) {
		for (int k = 0; k < 2 * QBD_BUFS && any; k++) {
			struct q1d_msg m;
			memset(&m, 0, sizeof(m));
			m.type = Q1D_BUFFER;
			m.index = Q1D_LINK_BUFS + (uint32_t)k;
			m.half = Q1D_STREAM_HALF;
			m.width = qs_scene_w;
			m.height = qs_scene_h;
			m.stride_px = qbd.b[k / QBD_BUFS][k % QBD_BUFS].stride_px;
			m.ubwc = qbd.b[k / QBD_BUFS][k % QBD_BUFS].ubwc;
			m.stream.buf = -1;
			any = send(sc->mon_sock, &m, sizeof(m), MSG_NOSIGNAL) == (ssize_t)sizeof(m) &&
			      qs_ahb.send_handle(qbd.b[k / QBD_BUFS][k % QBD_BUFS].ahb, sc->mon_sock) == 0;
		}
		qbd.sent_sock = any ? sc->mon_sock + 1 : 0;
	}
	if (any) {
		memset(out, 0, sizeof(*out));
		for (int k = 0; k < 3; k++)
			out->scale[k] = out->post[k] = 1;
		out->srgb = out->trivial = 1;
		out->buf = (int32_t)(h[0].own_buf ? h[0].own_buf : h[1].own_buf) - 1;
		for (int k = 0; k < 2; k++) {
			out->half[k] = h[k];
			out->half[k].none = !h[k].own_buf;
		}
	} else if (qbd.failed_ns && qbd.running && qbd.done) {
		qbd_free_locked(sc);
	} else if (qbd.made && now_ns() - qbd.used_ns > QBD_IDLE_NS) {
		bool shown = false;
		for (int i = 0; i < QD_MAX_IMAGES; i++)
			shown |= qbd.half[i][0].own_buf || qbd.half[i][1].own_buf;
		if (!shown) {
			qbd_free_locked(sc);
			LOG("backdrop: not used for %llu s: its buffers freed\n", QBD_IDLE_NS / 1000000000ull);
		}
	}
	pthread_mutex_unlock(&qbd.lock);
}

static void qsl_stats(void); // quest1_screenlight.c

//! Logged every 5 s with the display statistics.
static void qbd_stats(void)
{
	static uint64_t last;
	uint64_t t = now_ns();
	if (t - last < 5000000000ull)
		return;
	last = t;
	unsigned f = atomic_exchange(&qbd.n_frame, 0), d = atomic_exchange(&qbd.n_draw, 0), k = atomic_exchange(&qbd.n_keep, 0),
	         a = atomic_exchange(&qbd.n_all, 0), full = atomic_exchange(&qbd.n_full, 0);
	qer_stats();
	qpg_stats();
	qsl_stats();
	qw_stats();
	qk_stats();
	if (d || k || full)
		LOG("backdrop: of the eyes of 5 s, %u drew the surroundings apart, %u showed older ones, %u drew them in the frame (%u: too much "
		    "over them, %.0f %% %.0f %% now); %u draws over them of unknown place\n",
		    d, k, f, full, qbd.eye[0].area * 100, qbd.eye[1].area * 100, a);
}
