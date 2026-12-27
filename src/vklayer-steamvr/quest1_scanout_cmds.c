// quest1_scanout_cmds: the command hooks on the display image (render pass begin/end, viewports, draws, barriers, copies), with the HUD.
// Part of quest1_scanout.c (included by it, in this order: one translation unit with quest1_compat.c).

#include "quest1_hud.c"
#include "quest1_eyerect.c"
#include "quest1_backdrop.c"
#include "quest1_pagecut.c"
#include "quest1_roomview.c"
#include "quest1_walls.c"
#include "quest1_ctrls.c"
#include "quest1_screenlight.c"

static VKAPI_ATTR void VKAPI_CALL qs_CmdBeginRenderPass(VkCommandBuffer cb, const VkRenderPassBeginInfo *bi,
                                                       VkSubpassContents contents)
{
	QS_TRACE_NEXT(PFN_vkCmdBeginRenderPass, "vkCmdBeginRenderPass")
	su_flush(cb); // (quest1_sameupdate.c)
	qsl_pass(cb, bi->framebuffer);
	static PFN_vkCmdClearAttachments clear_attachments;
	if (!clear_attachments)
		clear_attachments = (PFN_vkCmdClearAttachments)device_of(cb)->gdpa(device_of(cb)->handle, "vkCmdClearAttachments");
	if (qs_trace_left > 0 && qs_trace_left--)
		LOG("trace: cb %p BeginRenderPass rp %p fb %p area %d,%d %ux%u clears %u\n", (void *)cb, (void *)bi->renderPass,
		    (void *)bi->framebuffer, bi->renderArea.offset.x, bi->renderArea.offset.y, bi->renderArea.extent.width,
		    bi->renderArea.extent.height, bi->clearValueCount);
	const VkRect2D a = bi->renderArea;
	VkRenderPassBeginInfo as_meant = *bi;
	as_meant.renderPass = rm_meant(bi);
	bi = &as_meant;
	qs_ts_begin_pass(cb, &a, (uint64_t)bi->renderPass);
	bool eye_pass = a.extent.width == QS_PANEL_W && a.extent.height == QS_PANEL_H && a.offset.y == 0 &&
	                (a.offset.x == 0 || a.offset.x == QS_PANEL_W);
	pthread_mutex_lock(&qs_twin_lock);
	const struct qs_twin *t = eye_pass ? qs_twin_find(qs_fbs, qs_nfbs, (uint64_t)bi->framebuffer) : NULL;
	int h = a.offset.x == QS_PANEL_W;
	VkFramebuffer twin = t ? (VkFramebuffer)t->twin[h] : VK_NULL_HANDLE;
	VkFramebuffer stream_fb = t ? (VkFramebuffer)t->stream[h] : VK_NULL_HANDLE;
	VkImage half_img = t ? (VkImage)t->img[h] : VK_NULL_HANDLE;
	pthread_mutex_unlock(&qs_twin_lock);
	VkRenderPassBeginInfo sb;
	int loaded_idx = -1, loaded_eye = -1; // an eye's first pass that is to clear nothing: its image and half (quest1_eyerect.c)
	VkClearValue bd_clear[QS_SFB_ATT];
	if (qs_scene_w && !eye_pass) { // an eye's pass into the scene image: into the eye's gralloc buffer instead
		bool scene_fb = false;
		pthread_mutex_lock(&qs_scene_lock);
		for (unsigned i = 0; i < qs_nsfbs; i++)
			scene_fb |= qs_scene_fbs[i].fb == (uint64_t)bi->framebuffer;
		pthread_mutex_unlock(&qs_scene_lock);
		struct qd_swapchain *sc = NULL;
		int idx = -1;
		pthread_mutex_lock(&qs_cbst_lock);
		typeof(qs_cbst[0]) *e = scene_fb ? qs_cbst_get(cb, true) : NULL;
		bool start = e && !e->in_run;
		pthread_mutex_unlock(&qs_cbst_lock);
		// the frame's swapchain index, known before vrcompositor acquires it: the eyes render into its buffers, and the
		// head-locked overlays into its set (quest1_hud.c), also while streaming
		bool streaming = start && e->runs == 0 && qs_pictured();
		if (start && e->runs == 0)
			idx = qs_reserve(&sc);
		// streaming, the picture composited by Monado (quest1_compose.c): the eyes into the frame's buffers, as in
		// scene mode, and no distortion pass
		// (an app's of the headset's own the same way, once its picture is known: quest1_appcopy.c)
		const bool link = streaming && qs_streaming();
		bool compose = streaming && idx >= 0 && (link ? qmc_want(sc) : qap_want(sc));
		pthread_mutex_lock(&qs_cbst_lock);
		if (start) {
			e->in_run = true;
			e->eye = e->runs == 0 ? qs_first_eye : 1 - qs_first_eye;
			if (e->runs++ == 0) {
				e->idx = idx;
				e->stream = streaming && !compose;
				e->compose = compose;
				e->own = compose && !link;
			}
			// streaming: into vrcompositor's images, for its distortion pass (which then runs into the frame's buffers)
			e->redirect = e->idx >= 0 && !e->stream;
			e->hud_cleared = false;
			e->hud_open = false;
			if (e->runs == 1)
				e->drawn = false;
			e->part = false;
			e->bd_mode = QBD_FRAME;
			e->bd_buf = -1;
			e->bd_open = e->bd_cleared = e->bd_seen = e->bd_over = false;
			e->pg_place = 0;
			e->pg_draw = e->pg_none = e->pg_would = false;
			e->nother = e->pg_nclear = e->pg_nahead = 0;
		}
		int started_eye = start ? e->eye : -1;
		VkImage target = VK_NULL_HANDLE;
		if (e && e->redirect) {
			pthread_mutex_lock(&qs_twin_lock);
			sc = qs_direct_scs[0];
			if (sc && (uint32_t)e->idx < sc->count)
				target = sc->half_image[e->eye][e->idx];
			pthread_mutex_unlock(&qs_twin_lock);
		}
		pthread_mutex_unlock(&qs_cbst_lock);
		if (started_eye >= 0) {
			qh_eye_start(started_eye);
			pthread_mutex_lock(&qs_cbst_lock);
			e = qs_cbst_get(cb, true);
			const bool plain = e->redirect && !e->compose && !e->stream && target;
			const int at = e->idx;
			const bool first = e->runs == 1;
			pthread_mutex_unlock(&qs_cbst_lock);
			int buf;
			const enum qbd_mode m = plain ? qbd_eye_start(sc, at, started_eye, first, &buf) : QBD_FRAME;
			if (m != QBD_FRAME) {
				pthread_mutex_lock(&qs_cbst_lock);
				e = qs_cbst_get(cb, true);
				e->bd_mode = m;
				e->bd_buf = buf;
				pthread_mutex_unlock(&qs_cbst_lock);
				// what is drawn over the surroundings, on nothing
				int color = 0;
				pthread_mutex_lock(&qs_scene_lock);
				for (unsigned i = 0; i < qs_nsfbs; i++)
					if (qs_scene_fbs[i].fb == (uint64_t)bi->framebuffer)
						color = (int)qs_scene_fbs[i].color;
				pthread_mutex_unlock(&qs_scene_lock);
				if (bi->clearValueCount > (uint32_t)color && bi->clearValueCount <= QS_SFB_ATT) {
					memcpy(bd_clear, bi->pClearValues, bi->clearValueCount * sizeof(bd_clear[0]));
					memset(&bd_clear[color], 0, sizeof(bd_clear[0]));
					as_meant.pClearValues = bd_clear;
				}
			}
		}
		VkFramebuffer stw = target ? qs_scene_twin(device_of(cb)->handle, bi->framebuffer, target) : VK_NULL_HANDLE;
		if (scene_fb) {
			// only what lies over another picture, on nothing: cleared where it is drawn (quest1_eyerect.c)
			const VkRect2D asked = bi->renderArea;
			bool part = false;
			if (started_eye >= 0 && stw) {
				const VkClearValue *depth = NULL;
				int at, color = -1;
				pthread_mutex_lock(&qs_cbst_lock);
				e = qs_cbst_get(cb, true);
				part = (e->compose || e->bd_mode != QBD_FRAME) && asked.offset.x == 0 && asked.offset.y == 0 &&
				       asked.extent.width == qs_scene_w && asked.extent.height == qs_scene_h;
				at = e->idx;
				pthread_mutex_unlock(&qs_cbst_lock);
				pthread_mutex_lock(&qs_scene_lock);
				for (unsigned i = 0; i < qs_nsfbs; i++)
					if (qs_scene_fbs[i].fb == (uint64_t)bi->framebuffer && qs_scene_fbs[i].ci.attachmentCount == 2 && bi->clearValueCount == 2)
						depth = &bi->pClearValues[1 - qs_scene_fbs[i].color], color = (int)qs_scene_fbs[i].color;
				pthread_mutex_unlock(&qs_scene_lock);
				part = part && depth && contents == VK_SUBPASS_CONTENTS_INLINE && qh_load_rp(bi->renderPass) != bi->renderPass;
				if (part) { // the whole of it is cleared now and then: to the same nothing as its parts are
					memmove(bd_clear, bi->pClearValues, 2 * sizeof(bd_clear[0]));
					const float veil = qer_clear_to_nothing(bd_clear[color].color.float32);
					q1_veil_asked(&qs_veil, veil, now_ns()); // (goes into the picture itself, as it is copied)
					static _Atomic bool told;
					if (veil > 0 && !atomic_exchange(&told, true))
						LOG("eyes: SteamVR darkens the picture behind its menu by clearing them to %.2f of black: done in the picture's copy\n", (double)veil);
					as_meant.pClearValues = bd_clear;
					depth = &bd_clear[1 - color];
				} else {
					q1_veil_asked(&qs_veil, 0, now_ns()); // (its veil, if any, is in it)
				}
				if (qer_eye_start(at, started_eye, part, depth))
					loaded_idx = at, loaded_eye = started_eye;
			}
			pthread_mutex_lock(&qs_cbst_lock);
			e = qs_cbst_get(cb, false);
			if (e && e->in_run) {
				if (started_eye >= 0)
					e->part = part;
				e->area = asked;
				e->cur_rp = (uint64_t)bi->renderPass;
				e->cur_fb = (uint64_t)(stw ? stw : bi->framebuffer);
				e->app_fb = (uint64_t)bi->framebuffer;
			}
			pthread_mutex_unlock(&qs_cbst_lock);
		}
		if (stw) {
			sb = *bi;
			sb.framebuffer = stw;
			bi = &sb;
		} else if (e && e->redirect) { // (cannot happen once the first pass of the eye had its twin)
			pthread_mutex_lock(&qs_cbst_lock);
			e->redirect = false;
			pthread_mutex_unlock(&qs_cbst_lock);
		}
	}
	if (twin && qs_scene_on) { // a distortion pass: its eye is in its gralloc buffer already, or gets copied there
		// an app's frame with no eye pass (nothing over it): decided here, a stream's is at its copy (qmc_noeye)
		const bool app = qap_showing();
		pthread_mutex_lock(&qs_cbst_lock);
		typeof(qs_cbst[0]) *e = qs_cbst_get(cb, app);
		const bool fresh = app && e->runs == 0 && !e->noeye;
		pthread_mutex_unlock(&qs_cbst_lock);
		const bool want = fresh && half_img && qap_want(qs_direct_scs[0]);
		pthread_mutex_lock(&qs_cbst_lock);
		e = qs_cbst_get(cb, false);
		if (want && e)
			e->compose = e->noeye = true;
		bool rendered = e && e->in_run && e->redirect, run = e && e->in_run;
		const bool noeye = e && e->noeye && e->runs == 0;
		int eye = e ? e->eye : -1, idx = e ? e->idx : -1;
		unsigned runs = e ? e->runs : 0;
		if (e) {
			e->in_run = false;
			e->dist_half = h; // (a composited frame's uniforms, at its draws: qmc_capture)
		}
		pthread_mutex_unlock(&qs_cbst_lock);
		if (rendered) {
			struct qd_swapchain *sc = qs_direct_scs[0];
			bool right = eye == h && sc && (uint32_t)idx < sc->count && sc->half_image[h][idx] == half_img;
			if (!right) {
				static int logged;
				if (logged++ < 4)
					LOG("direct scanout: scene mode: eye %d rendered into %d/%d, distortion pass for %d: learnt\n", eye,
					    eye, idx, h);
				qs_first_eye = runs == 1 ? h : 1 - h;
			}
			rm_flush(cb);
			pthread_mutex_lock(&qs_cbst_lock);
			qs_cbst_get(cb, true)->skipping = true;
			pthread_mutex_unlock(&qs_cbst_lock);
			return; // dropped: Monado's warp does the lens from the eye's render
		}
		if (noeye && half_img) {
			// a frame with no eye pass, composited by Monado (quest1_compose.c, qmc_noeye): the picture went into a
			// stream buffer and Monado reads it alone, this pass is dropped. Its swapchain index is its buffer's.
			int found = -1;
			pthread_mutex_lock(&qs_twin_lock);
			struct qd_swapchain *sc = qs_direct_scs[0];
			for (uint32_t i = 0; sc && i < sc->count && i < QD_MAX_IMAGES && found < 0; i++)
				if (sc->half_image[h][i] == half_img)
					found = (int)i;
			pthread_mutex_unlock(&qs_twin_lock);
			// (no picture copied into a stream buffer yet: the last copy is still in vrcompositor's, the pass runs)
			// (an app's is copied at the submit)
			const bool drop = found >= 0 && (app || qmc_latest() >= 0);
			pthread_mutex_lock(&qs_cbst_lock);
			e = qs_cbst_get(cb, false);
			if (e) {
				e->idx = drop ? found : e->idx;
				e->compose = drop;
				e->noeye = drop;
				e->skipping = drop;
			}
			pthread_mutex_unlock(&qs_cbst_lock);
			if (drop) {
				rm_flush(cb);
				static int logged;
				if (!logged++)
					LOG("stream: composited by Monado with no eye pass: the distortion pass dropped (image %d)\n", found);
				return;
			}
			static int logged;
			if (logged++ < 4)
				LOG("stream: a frame with no eye pass not composited (image %d, picture %d)\n", found, qmc_latest());
		}
		if (half_img && stream_fb && qs_pictured()) { // vrlink's frame, or an app's: the pass runs, stretched over the buffer
			rm_flush(cb);
			pthread_mutex_lock(&qs_cbst_lock);
			e = qs_cbst_get(cb, false);
			if (e)
				e->scene = 0;
			pthread_mutex_unlock(&qs_cbst_lock);
			qer_overwritten(half_img);
			VkRenderPassBeginInfo s = *bi;
			s.framebuffer = stream_fb;
			s.renderArea = (VkRect2D){{0, 0}, {qs_scene_w, qs_scene_h}};
			rm_begin(cb, &s, contents, true); // (never merged)
			next(cb, &s, contents);
			qs_set_scaled(cb, h ? QS_PANEL_W : 0);
			static int logged;
			if (!logged++)
				LOG("direct scanout: scene mode: a stream's or an app's frames, the distortion pass runs over the %ux%u buffers\n",
				    qs_scene_w, qs_scene_h);
			return;
		}
		if (half_img) { // (also notes the render size when it differs: qs_scene_copy)
			(void)run;
			rm_flush(cb);
			if (qs_scene_copy(cb, half_img)) {
				qer_overwritten(half_img);
				return;
			}
		}
	}
	if (rm_begin(cb, bi, contents, eye_pass))
		return; // it continues the open render pass
	if (twin) { // the eye's own buffer (half_image[h]) at x = 0
		VkRenderPassBeginInfo b = *bi;
		b.framebuffer = twin;
		b.renderArea.offset.x = 0;
		next(cb, &b, contents);
		if (h)
			qs_set_shifted(cb, true);
		return;
	}
	if (loaded_idx >= 0) {
		sb = *bi;
		sb.renderPass = qh_load_rp(bi->renderPass);
		next(cb, &sb, contents);
		qer_begun(cb, loaded_idx, loaded_eye);
		return;
	}
	// fallback without a twin: run the pass over the whole image
	VkRenderPass load = VK_NULL_HANDLE;
	if (contents == VK_SUBPASS_CONTENTS_INLINE && eye_pass && !getenv("QUEST1_DIRECT_NO_FULL_PASS"))
		load = qs_rp_load_variant(bi->renderPass);
	if (!load) {
		next(cb, bi, contents);
		return;
	}
	VkRenderPassBeginInfo full = *bi;
	full.renderPass = load;
	full.renderArea = (VkRect2D){{0, 0}, {2 * QS_PANEL_W, QS_PANEL_H}};
	next(cb, &full, contents);
	if (bi->clearValueCount > 0) {
		VkClearAttachment ca = {VK_IMAGE_ASPECT_COLOR_BIT, 0, bi->pClearValues[0]};
		VkClearRect cr = {a, 0, 1};
		clear_attachments(cb, 1, &ca, 1, &cr);
	}
}

//! The viewport that the driver gets, for quest1_roomview.c
static void qrv_viewport(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkViewport *v)
{
	if (first || !n || !qs_scene_w)
		return;
	pthread_mutex_lock(&qs_cbst_lock);
	typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	if (e) {
		e->vp = v[0];
		e->have_vp = true;
	}
	pthread_mutex_unlock(&qs_cbst_lock);
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdSetViewport(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkViewport *v)
{
	QS_TRACE_NEXT(PFN_vkCmdSetViewport, "vkCmdSetViewport")
	if (qs_trace_left > 0 && qs_trace_left--)
		for (uint32_t i = 0; i < n; i++)
			LOG("trace: cb %p SetViewport %u: %.1f,%.1f %.1fx%.1f\n", (void *)cb, first + i, v[i].x, v[i].y,
			    v[i].width, v[i].height);
	if (n <= 4 && qs_is_shifted(cb)) {
		VkViewport s[4];
		for (uint32_t i = 0; i < n; i++) {
			s[i] = v[i];
			s[i].x -= QS_PANEL_W;
		}
		qrv_viewport(cb, first, n, s);
		next(cb, first, n, s);
		return;
	}
	int off = n <= 4 && qs_scene_w ? qs_scaled_off(cb) : -1;
	if (off >= 0) {
		const float sx = (float)qs_scene_w / QS_PANEL_W, sy = (float)qs_scene_h / QS_PANEL_H;
		VkViewport s[4];
		for (uint32_t i = 0; i < n; i++) {
			s[i] = v[i];
			s[i].x = (v[i].x - off) * sx;
			s[i].y = v[i].y * sy;
			s[i].width = v[i].width * sx;
			s[i].height = v[i].height * sy;
		}
		qrv_viewport(cb, first, n, s);
		next(cb, first, n, s);
		return;
	}
	qrv_viewport(cb, first, n, v);
	next(cb, first, n, v);
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdSetScissor(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkRect2D *r)
{
	QS_TRACE_NEXT(PFN_vkCmdSetScissor, "vkCmdSetScissor")
	if (qs_trace_left > 0 && qs_trace_left--)
		for (uint32_t i = 0; i < n; i++)
			LOG("trace: cb %p SetScissor %u: %d,%d %ux%u\n", (void *)cb, first + i, r[i].offset.x, r[i].offset.y,
			    r[i].extent.width, r[i].extent.height);
	if (n <= 4 && qs_is_shifted(cb)) {
		VkRect2D s[4];
		for (uint32_t i = 0; i < n; i++) {
			s[i] = r[i];
			s[i].offset.x = s[i].offset.x >= QS_PANEL_W ? s[i].offset.x - QS_PANEL_W : 0;
		}
		next(cb, first, n, s);
		return;
	}
	int off = n <= 4 && qs_scene_w ? qs_scaled_off(cb) : -1;
	if (off >= 0) {
		VkRect2D s[4];
		for (uint32_t i = 0; i < n; i++) {
			int x0 = r[i].offset.x - off, x1 = x0 + (int)r[i].extent.width;
			int y0 = r[i].offset.y, y1 = y0 + (int)r[i].extent.height;
			x0 = x0 < 0 ? 0 : (int)((int64_t)x0 * qs_scene_w / QS_PANEL_W);
			y0 = y0 < 0 ? 0 : (int)((int64_t)y0 * qs_scene_h / QS_PANEL_H);
			x1 = x1 <= 0 ? 0 : (int)(((int64_t)x1 * qs_scene_w + QS_PANEL_W - 1) / QS_PANEL_W);
			y1 = y1 <= 0 ? 0 : (int)(((int64_t)y1 * qs_scene_h + QS_PANEL_H - 1) / QS_PANEL_H);
			s[i] = (VkRect2D){{x0, y0}, {(uint32_t)(x1 > x0 ? x1 - x0 : 0), (uint32_t)(y1 > y0 ? y1 - y0 : 0)}};
		}
		next(cb, first, n, s);
		return;
	}
	if (qs_scene_w && first == 0 && n) {
		pthread_mutex_lock(&qs_cbst_lock);
		qs_cbst_get(cb, true)->scissor = r[0];
		pthread_mutex_unlock(&qs_cbst_lock);
	}
	next(cb, first, n, r);
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdDispatch(VkCommandBuffer cb, uint32_t x, uint32_t y, uint32_t z)
{
	QS_TRACE_NEXT(PFN_vkCmdDispatch, "vkCmdDispatch")
	rm_flush(cb);
	if (qs_trace_left > 0 && qs_trace_left--)
		LOG("trace: cb %p Dispatch %u %u %u\n", (void *)cb, x, y, z);
	next(cb, x, y, z);
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdDispatchBase(VkCommandBuffer cb, uint32_t bx, uint32_t by, uint32_t bz,
                                                    uint32_t x, uint32_t y, uint32_t z)
{
	QS_TRACE_NEXT(PFN_vkCmdDispatchBase, "vkCmdDispatchBase")
	rm_flush(cb);
	if (qs_trace_left > 0 && qs_trace_left--)
		LOG("trace: cb %p DispatchBase %u %u %u + %u %u %u\n", (void *)cb, bx, by, bz, x, y, z);
	next(cb, bx, by, bz, x, y, z);
}

//! The fragment shader's file of the pipeline bound now, for the trace
static const char *qs_drawn_name(VkCommandBuffer cb)
{
	pthread_mutex_lock(&qs_cbst_lock);
	const typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	const VkPipeline p = e ? (VkPipeline)e->pipe : VK_NULL_HANDLE;
	pthread_mutex_unlock(&qs_cbst_lock);
	const char *name = p ? qd_pipeline_name(p) : NULL;
	return name ? name : "a shader not of SteamVR's files";
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdDraw(VkCommandBuffer cb, uint32_t vc, uint32_t ic, uint32_t fv, uint32_t fi)
{
	QS_TRACE_NEXT(PFN_vkCmdDraw, "vkCmdDraw")
	if (qs_skipping(cb) || qsl_draw(cb, false, vc))
		return;
	const enum qbd_is is = qbd_before_draw(cb, vc);
	if (is == QBD_IS_LEFT_OUT)
		return;
	qh_leave(cb);
	if (is == QBD_IS_OVER)
		qbd_covers(cb, vc, false);
	rm_draw(cb);
	if (is == QBD_IS_BACK)
		qbd_enter(cb); // (a split in rm_draw went back to the eye's buffer)
	if (qs_trace_left > 0 && qs_trace_left--)
		LOG("trace: cb %p Draw %u x%u\n", (void *)cb, vc, ic);
	qs_ts_draw(cb, vc * ic);
	VkRect2D whole = {0};
	pthread_mutex_lock(&qs_cbst_lock);
	const typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	if (e && !e->in_run)
		whole = e->scissor;
	pthread_mutex_unlock(&qs_cbst_lock);
	if (!rm_strips(cb, &whole, vc, ic, fv, fi, next))
		next(cb, vc, ic, fv, fi);
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdDrawIndexed(VkCommandBuffer cb, uint32_t n, uint32_t ic, uint32_t fi, int32_t vo,
                                                   uint32_t fin)
{
	QS_TRACE_NEXT(PFN_vkCmdDrawIndexed, "vkCmdDrawIndexed")
	if (qs_skipping(cb)) {
		qmc_capture(cb); // a composited frame: what the distortion draw would have read (quest1_compose.c)
		return;
	}
	if (qsl_draw(cb, true, n))
		return; // the light of a 2D stream's screen: another frame's part of it
	if (qw_draw(cb, n, ic, fi, vo, fin))
		return; // the play area's walls: with the app's picture
	if (qk_draw(cb, n, ic, fi, vo, fin))
		return; // the controllers over a stream: in a picture of the layer's own, at the panels' rate
	qk_note(cb);
	if (qrv_draw(cb, n, ic, fi, vo, fin, next))
		return; // the room view under a keyed stream: into a picture of its own
	const enum qbd_is is = qbd_before_draw(cb, n); // SteamVR's surroundings: into a buffer of theirs, or not at all
	if (is == QBD_IS_LEFT_OUT)
		return;
	if (!qh_before_draw(cb, n)) { // a head-locked quad: into its own buffer
		qh_leave(cb);
		if (is == QBD_IS_OVER)
			qbd_covers(cb, n, true);
	}
	rm_draw(cb);
	if (is == QBD_IS_BACK)
		qbd_enter(cb); // (a split in rm_draw went back to the eye's buffer)
	if (qs_trace_left > 0 && qs_trace_left--)
		LOG("trace: cb %p DrawIndexed %u x%u first %u, %s\n", (void *)cb, n, ic, fi, qs_drawn_name(cb));
	qs_ts_draw(cb, n * ic);
	if (atomic_load(&qs_app_ns) && qap_showing())
		qap_learn(cb); // (what an app's frame reads: quest1_compose.c)
	if (qpg_draw(cb, n, ic, fi, vo, fin, next))
		return;
	next(cb, n, ic, fi, vo, fin);
}

static void qd_push_insets(VkCommandBuffer cb, VkPipeline p); // quest1_compat_pipelines.c

static VkPipeline qd_room_pipeline(VkPipeline p);  // quest1_compat_pipelines.c
static VkPipeline qd_plain_pipeline(VkPipeline p); // quest1_compat_pipelines.c

static VKAPI_ATTR void VKAPI_CALL qs_CmdBindPipeline(VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipeline p)
{
	QS_TRACE_NEXT(PFN_vkCmdBindPipeline, "vkCmdBindPipeline")
	if (qs_trace_left > 0 && qs_trace_left--)
		LOG("trace: cb %p BindPipeline %s %p\n", (void *)cb, bp == VK_PIPELINE_BIND_POINT_COMPUTE ? "compute" : "graphics",
		    (void *)p);
	const VkPipeline bound = p;
	if (bp == VK_PIPELINE_BIND_POINT_GRAPHICS && qs_scene_w) {
		pthread_mutex_lock(&qs_cbst_lock);
		typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
		if (e) {
			e->pipe = (uint64_t)p;
			e->walls = qd_pipeline_walls(p);
		}
		pthread_mutex_unlock(&qs_cbst_lock);
	}
	if (bp == VK_PIPELINE_BIND_POINT_GRAPHICS) {
		p = qd_room_pipeline(p);  // the room view under a keyed stream (quest1_compat_pipelines.c)
		p = qd_plain_pipeline(p); // the distortion pass without the chroma key while the stream is not keyed
	}
	next(cb, bp, p);
	if (bp == VK_PIPELINE_BIND_POINT_GRAPHICS)
		qd_push_insets(cb, bound); // Steam Link VR's insets for the distortion pass (quest1_compat_pipelines.c)
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdEndRenderPass(VkCommandBuffer cb)
{
	QS_TRACE_NEXT(PFN_vkCmdEndRenderPass, "vkCmdEndRenderPass")
	if (qs_trace_left > 0 && qs_trace_left--)
		LOG("trace: cb %p EndRenderPass\n", (void *)cb);
	if (qs_skipping(cb)) { // a dropped distortion pass ends
		pthread_mutex_lock(&qs_cbst_lock);
		qs_cbst_get(cb, true)->skipping = false;
		pthread_mutex_unlock(&qs_cbst_lock);
		return;
	}
	if (rm_end(cb)) { // held back: the next pass may continue it
		qs_ts_end_pass(cb);
		return;
	}
	next(cb);
	qs_hud_closed(cb);
	qs_set_shifted(cb, false);
	qs_set_scaled(cb, -1);
	qs_ts_end_pass(cb);
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdPipelineBarrier(VkCommandBuffer cb, VkPipelineStageFlags src, VkPipelineStageFlags dst,
                                                       VkDependencyFlags dep, uint32_t nm, const VkMemoryBarrier *m,
                                                       uint32_t nb, const VkBufferMemoryBarrier *b, uint32_t ni,
                                                       const VkImageMemoryBarrier *im)
{
	QS_TRACE_NEXT(PFN_vkCmdPipelineBarrier, "vkCmdPipelineBarrier")
	if (qs_trace_left > 0 && qs_trace_left--) {
		LOG("trace: cb %p PipelineBarrier 0x%x -> 0x%x, %u mem %u buf %u img\n", (void *)cb, src, dst, nm, nb, ni);
		for (uint32_t i = 0; i < ni; i++)
			LOG("trace:   image %p layout %d -> %d access 0x%x -> 0x%x\n", (void *)im[i].image, im[i].oldLayout,
			    im[i].newLayout, im[i].srcAccessMask, im[i].dstAccessMask);
	}
	qpg_note_levels(ni, im); // (quest1_pagecut.c)
	for (uint32_t i = 0; qs_scene_on && i < ni; i++) {
		if (im[i].oldLayout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ||
		    im[i].newLayout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
			continue;
		uint32_t sh = 0, sw;
		pthread_mutex_lock(&qs_scene_lock);
		sw = qs_scene_img_size((uint64_t)im[i].image, &sh);
		pthread_mutex_unlock(&qs_scene_lock);
		if (sw) {
			pthread_mutex_lock(&qs_cbst_lock);
			typeof(qs_cbst[0]) *e = qs_cbst_get(cb, true);
			e->scene = (uint64_t)im[i].image;
			e->w = sw;
			e->h = sh;
			pthread_mutex_unlock(&qs_cbst_lock);
		}
	}
	if (rm_barrier(cb, nm, nb, b, ni))
		return; // the uniform buffers it covers are read through copies
	next(cb, src, dst, dep, nm, m, nb, b, ni, im);
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdCopyBufferToImage(VkCommandBuffer cb, VkBuffer buf, VkImage img, VkImageLayout l,
                                                         uint32_t n, const VkBufferImageCopy *r)
{
	QS_TRACE_NEXT(PFN_vkCmdCopyBufferToImage, "vkCmdCopyBufferToImage")
	rm_flush(cb);
	if (qs_trace_left > 0 && qs_trace_left--)
		LOG("trace: cb %p CopyBufferToImage %p %ux%u\n", (void *)cb, (void *)img, n ? r[0].imageExtent.width : 0,
		    n ? r[0].imageExtent.height : 0);
	next(cb, buf, img, l, n, r);
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdCopyImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d,
                                                 VkImageLayout dl, uint32_t n, const VkImageCopy *r)
{
	QS_TRACE_NEXT(PFN_vkCmdCopyImage, "vkCmdCopyImage")
	rm_flush(cb);
	if (qs_trace_left > 0 && qs_trace_left--)
		LOG("trace: cb %p CopyImage %p -> %p %ux%u\n", (void *)cb, (void *)s, (void *)d, n ? r[0].extent.width : 0,
		    n ? r[0].extent.height : 0);
	next(cb, s, sl, d, dl, n, r);
}

//! The 4x system layer resolves each eye into the image its distortion pass reads. In scene mode the eye has 1 sample
//! (quest1_single.h). Until 2026-12-23 the resolve went on as asked, and the copy it stands for was not noted: whenever
//! no buffer of Monado's was free, the distortion pass ran into one, for Monado to distort it once more.
static VKAPI_ATTR void VKAPI_CALL qs_CmdResolveImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d,
                                                    VkImageLayout dl, uint32_t n, const VkImageResolve *r)
{
	QS_TRACE_NEXT(PFN_vkCmdResolveImage, "vkCmdResolveImage")
	rm_flush(cb);
	uint32_t sh = 0, sw = 0;
	if (qs_scene_on) {
		pthread_mutex_lock(&qs_scene_lock);
		sw = qs_scene_img_size((uint64_t)d, &sh);
		pthread_mutex_unlock(&qs_scene_lock);
	}
	pthread_mutex_lock(&qs_cbst_lock);
	typeof(qs_cbst[0]) *e = sw ? qs_cbst_get(cb, true) : NULL;
	const enum qs_single_resolve what = qs_single_resolve(e != NULL, e && e->in_run && e->redirect);
	if (what == QS_RESOLVE_COPY)
		e->scene = (uint64_t)d, e->w = sw, e->h = sh; // (as qs_CmdPipelineBarrier notes the 1-sample layer's)
	pthread_mutex_unlock(&qs_cbst_lock);
	if (qs_trace_left > 0 && qs_trace_left--)
		LOG("trace: cb %p ResolveImage %p -> %p: %s\n", (void *)cb, (void *)s, (void *)d,
		    what == QS_RESOLVE ? "resolved" : what == QS_RESOLVE_DROP ? "dropped" : "copied");
	if (what == QS_RESOLVE_DROP)
		return;
	if (what == QS_RESOLVE) {
		next(cb, s, sl, d, dl, n, r);
		return;
	}
	static PFN_vkCmdCopyImage copy;
	if (!copy)
		copy = (PFN_vkCmdCopyImage)device_of(cb)->gdpa(device_of(cb)->handle, "vkCmdCopyImage");
	for (uint32_t i = 0; i < n; i++) {
		const VkImageCopy c = {r[i].srcSubresource, r[i].srcOffset, r[i].dstSubresource, r[i].dstOffset, r[i].extent};
		copy(cb, s, sl, d, dl, 1, &c);
	}
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdBlitImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d,
                                                 VkImageLayout dl, uint32_t n, const VkImageBlit *r, VkFilter f)
{
	QS_TRACE_NEXT(PFN_vkCmdBlitImage, "vkCmdBlitImage")
	rm_flush(cb);
	if (qs_trace_left > 0 && qs_trace_left--)
		LOG("trace: cb %p BlitImage %p -> %p\n", (void *)cb, (void *)s, (void *)d);
	next(cb, s, sl, d, dl, n, r, f);
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdBindDescriptorSets(VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipelineLayout pl,
                                                          uint32_t first, uint32_t n, const VkDescriptorSet *sets,
                                                          uint32_t nd, const uint32_t *dyn)
{
	QS_TRACE_NEXT(PFN_vkCmdBindDescriptorSets, "vkCmdBindDescriptorSets")
	if (qs_trace_left > 0 && qs_trace_left--)
		LOG("trace: cb %p BindDescriptorSets %u..%u\n", (void *)cb, first, first + n);
	if (qs_scene_w && first == 0 && n && bp == VK_PIPELINE_BIND_POINT_GRAPHICS) {
		pthread_mutex_lock(&qs_cbst_lock);
		qs_cbst_get(cb, true)->set0 = (uint64_t)sets[0];
		pthread_mutex_unlock(&qs_cbst_lock);
	}
	next(cb, bp, pl, first, n, sets, nd, dyn);
	rm_bind(cb, bp, pl, first, n, sets, nd);
	qsp_bind(cb, bp, pl, first, n, sets, nd); // (the stream's pose, quest1_modifier.c)
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdPushConstants(VkCommandBuffer cb, VkPipelineLayout pl, VkShaderStageFlags st,
                                                     uint32_t off, uint32_t size, const void *v)
{
	QS_TRACE_NEXT(PFN_vkCmdPushConstants, "vkCmdPushConstants")
	if (qs_trace_left > 0 && qs_trace_left--)
		LOG("trace: cb %p PushConstants %u+%u\n", (void *)cb, off, size);
	next(cb, pl, st, off, size, v);
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdClearAttachments(VkCommandBuffer cb, uint32_t n, const VkClearAttachment *a,
                                                        uint32_t nr, const VkClearRect *r)
{
	QS_TRACE_NEXT(PFN_vkCmdClearAttachments, "vkCmdClearAttachments")
	if (qs_skipping(cb))
		return;
	qbd_before_draw(cb, 0);
	qh_leave(cb);
	qbd_covers_all(cb);
	next(cb, n, a, nr, r);
}

static VKAPI_ATTR void VKAPI_CALL qs_CmdNextSubpass(VkCommandBuffer cb, VkSubpassContents c)
{
	QS_TRACE_NEXT(PFN_vkCmdNextSubpass, "vkCmdNextSubpass")
	if (!qs_skipping(cb))
		next(cb, c);
}

static PFN_vkVoidFunction qs_trace_proc(const char *name)
{
	if (strcmp(name, "vkCmdClearAttachments") == 0)
		return (PFN_vkVoidFunction)qs_CmdClearAttachments;
	if (strcmp(name, "vkCmdNextSubpass") == 0)
		return (PFN_vkVoidFunction)qs_CmdNextSubpass;
	PFN_vkVoidFunction f = rm_proc(name);
	if (f)
		return f;
#define T(n) if (strcmp(name, "vk" #n) == 0) return (PFN_vkVoidFunction)qs_##n;
	T(CmdEndRenderPass)
	T(CreateImageView)
	T(DestroyImageView)
	T(CreateFramebuffer)
	T(DestroyFramebuffer)
	T(CmdPipelineBarrier)
	T(CmdCopyBufferToImage)
	T(CmdCopyImage)
	T(CmdResolveImage)
	T(CmdBlitImage)
	T(CmdBindDescriptorSets)
	T(CmdPushConstants)
	T(CmdBeginRenderPass)
	T(CmdSetViewport)
	T(CmdSetScissor)
	T(CmdDispatch)
	T(CmdDispatchBase)
	T(CmdDraw)
	T(CmdDrawIndexed)
	T(CmdBindPipeline)
	T(CmdBindVertexBuffers)
	T(CreateRenderPass)
	T(DestroyRenderPass)
#undef T
	if (strcmp(name, "vkCmdDispatchBaseKHR") == 0)
		return (PFN_vkVoidFunction)qs_CmdDispatchBase;
	return NULL;
}
