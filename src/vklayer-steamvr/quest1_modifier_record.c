// quest1_modifier_record: each stream frame's copy and inset pass, recorded once (the PC's black pictures left out).
// Part of quest1_modifier.c (included by it, in this order: one translation unit).

//! NV12 image n's luma, 512 samples spread over the frame; false if it is not mapped. Each sample's cache line is cleaned
//! and invalidated first: the decoder wrote the frame behind the CPU's cache.
static bool qnv_luma(int n, uint8_t luma[Q1_BLACK_N])
{
	pthread_mutex_lock(&qdb_lock);
	const uint8_t *y = qnv[n].map;
	uint32_t w = qnv[n].w, h = qnv[n].h;
	size_t len = qnv[n].map_len;
	pthread_mutex_unlock(&qdb_lock);
	size_t pitch = (w + 127u) & ~(size_t)127u; // venus's rows
	if (!y || !w || !h || pitch * h > len)
		return false;
	enum { ROWS = 32, COLS = 16 };
	const volatile uint8_t *at[ROWS * COLS];
	for (unsigned r = 0; r < ROWS; r++)
		for (unsigned c = 0; c < COLS; c++)
			at[r * COLS + c] = y + (size_t)((2 * r + 1) * h / (2 * ROWS)) * pitch + (2 * c + 1) * w / (2 * COLS);
#if defined(__aarch64__)
	for (unsigned i = 0; i < ROWS * COLS; i++)
		__asm__ volatile("dc civac, %0" ::"r"(at[i]) : "memory");
	__asm__ volatile("dsb ish" ::: "memory");
#endif
	for (unsigned i = 0; i < ROWS * COLS; i++)
		luma[i] = *at[i];
	return true;
}

//! Older pictures shown again (quest1_repeat.h), with qhold.lock
static struct q1_repeat qrep;
static unsigned qrep_count;
static uint64_t qrep_log_ns;

//! Whether the frame of NV12 image nv12 is one of the PC's black ones, to be left out (quest1_blackhold.h).
static bool qcp_hold(VkImage nv12)
{
	pthread_mutex_lock(&qhold.lock);
	if (nv12 == qhold.last) {
		bool held = qhold.last_held;
		pthread_mutex_unlock(&qhold.lock);
		return held;
	}
	int n = qnv_find(nv12);
	uint8_t luma[Q1_BLACK_N];
	const bool read = n >= 0 && qnv_luma(n, luma);
	uint64_t now = now_ns();
	if (read && !q1_repeat_flat(luma, 512)) {
		const int back = q1_repeat_push(&qrep, q1_repeat_sig(luma, 512));
		if (back) {
			qrep_count++;
			if (now - qrep_log_ns > 1000000000ull) { // the time of day, to match against what is seen worn
				time_t t = time(NULL);
				struct tm tm;
				localtime_r(&t, &tm);
				LOG("stream: %02d:%02d:%02d an older picture shown again (%d pictures back; %u so far)\n", tm.tm_hour,
				    tm.tm_min, tm.tm_sec, back, qrep_count);
				qrep_log_ns = now;
			}
		}
	}
	const bool held = read && q1_blackhold(&qhold.rule, luma, now);
	qhold.last = nv12;
	qhold.last_held = held;
	if (qhold.rule.held != qhold.logged && now - qhold.log_ns > 10000000000ull) {
		LOG("stream: %u black pictures of the PC left out so far, in %u runs (%u went on and were shown)\n", qhold.rule.held,
		    qhold.rule.runs, qhold.rule.went_on);
		qhold.logged = qhold.rule.held;
		qhold.log_ns = now;
	}
	pthread_mutex_unlock(&qhold.lock);
	return held;
}

static void qsp_picture(VkCommandBuffer cb, VkImage image, bool fresh); // quest1_modifier_pose.c
// quest1_compose.c: the picture composited by Monado
static bool qmc_composes(VkCommandBuffer cb);
static int qmc_take(VkFramebuffer *fb, uint32_t w, uint32_t h);
static void qmc_copied(VkCommandBuffer cb, int s, uint32_t baked);
static uint32_t qmc_key(struct qcp_key *k);
static int qmc_latest(void);
static bool ql_live(void); // quest1_live.c

//! The copy of NV12 image c's frame into `target`, of its size (outside a render pass). For Monado (`keyed`) the key of a keyed one goes here, once a
//! picture: the colour taken out, 0 none. `top`: on the GPU's highest ring, which nothing interrupts.
static uint32_t qcp_draw_picture(VkCommandBuffer cb, const struct qnv_copy *c, VkFramebuffer target, bool keyed, bool top)
{
	static PFN_vkCmdBeginRenderPass begin;
	static PFN_vkCmdEndRenderPass end;
	static PFN_vkCmdBindPipeline bind;
	static PFN_vkCmdBindDescriptorSets sets;
	static PFN_vkCmdSetViewport viewport;
	static PFN_vkCmdSetScissor scissor;
	static PFN_vkCmdPushConstants push;
	static _Atomic(PFN_vkCmdDraw) draw;
	if (!atomic_load(&draw)) {
		struct device *d = device_of(cb);
		begin = (PFN_vkCmdBeginRenderPass)d->gdpa(d->handle, "vkCmdBeginRenderPass");
		end = (PFN_vkCmdEndRenderPass)d->gdpa(d->handle, "vkCmdEndRenderPass");
		bind = (PFN_vkCmdBindPipeline)d->gdpa(d->handle, "vkCmdBindPipeline");
		sets = (PFN_vkCmdBindDescriptorSets)d->gdpa(d->handle, "vkCmdBindDescriptorSets");
		viewport = (PFN_vkCmdSetViewport)d->gdpa(d->handle, "vkCmdSetViewport");
		scissor = (PFN_vkCmdSetScissor)d->gdpa(d->handle, "vkCmdSetScissor");
		push = (PFN_vkCmdPushConstants)d->gdpa(d->handle, "vkCmdPushConstants");
		atomic_store(&draw, (PFN_vkCmdDraw)d->gdpa(d->handle, "vkCmdDraw"));
	}
	struct qcp_key key = {{0}};
	const uint32_t baked = keyed && qcs.pipe_key && qcp_stream_keyed() ? qmc_key(&key) : 0;
	key.veil = keyed ? q1_veil_by(&qs_veil, now_ns()) : (struct q1_veil_by){1, 0, 1}; // (vrcompositor's own composition has the eye's)
	const bool dark = !baked && qcs.pipe_veil && key.veil.gain < 1;
	bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, baked ? qcs.pipe_key : dark ? qcs.pipe_veil : qcs.pipe);
	if (baked || dark)
		push(cb, qcs.pl_key, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(key), &key);
	const VkViewport v = {0, 0, (float)c->w, (float)c->h, 0, 1};
	viewport(cb, 0, 1, &v);
	sets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, baked || dark ? qcs.pl_key : qcs.pl, 0, 1, &c->set, 0, NULL);
	// In passes of 512 rows: the GPU leaves a program's work for one of a higher ring between two passes, not within a draw, and Monado's
	// warp, which has 6 ms at 104 Hz, waited up to 1.8 ms for the whole atlas in one (2026-12-24). On the warp's own ring they are for nothing,
	// and a pass costs 0.05 ms by itself (quest1_walls_draw.c, 2026-12-25).
	const uint32_t rows = top ? c->h : 512;
	for (uint32_t y = 0; y < c->h; y += rows) {
		const VkRect2D area = {{0, (int32_t)y}, {c->w, c->h - y < rows ? c->h - y : rows}};
		const VkRenderPassBeginInfo bi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, y ? qcs.rp_more : qcs.rp, target, area, 0, NULL};
		begin(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
		scissor(cb, 0, 1, &area);
		atomic_load(&draw)(cb, 3, 1, 0, 0);
		end(cb);
	}
	return baked;
}

//! Record the copy of NV12 image k's frame into its RGBA image (outside a render pass).
static void qcp_record(VkCommandBuffer cb, int k)
{
	struct device *d = device_of(cb);
	static PFN_vkCmdBeginRenderPass begin;
	static PFN_vkCmdEndRenderPass end;
	static PFN_vkCmdBindPipeline bind;
	static PFN_vkCmdBindDescriptorSets sets;
	static PFN_vkCmdSetViewport viewport;
	static PFN_vkCmdSetScissor scissor;
	static PFN_vkCmdDraw draw;
	static PFN_vkCmdBlitImage blit;
	static PFN_vkCmdPipelineBarrier barrier;
	static PFN_vkCmdPushConstants push;
	if (!draw) {
		VkDevice dev = d->handle;
		begin = (PFN_vkCmdBeginRenderPass)d->gdpa(dev, "vkCmdBeginRenderPass");
		end = (PFN_vkCmdEndRenderPass)d->gdpa(dev, "vkCmdEndRenderPass");
		bind = (PFN_vkCmdBindPipeline)d->gdpa(dev, "vkCmdBindPipeline");
		sets = (PFN_vkCmdBindDescriptorSets)d->gdpa(dev, "vkCmdBindDescriptorSets");
		viewport = (PFN_vkCmdSetViewport)d->gdpa(dev, "vkCmdSetViewport");
		scissor = (PFN_vkCmdSetScissor)d->gdpa(dev, "vkCmdSetScissor");
		blit = (PFN_vkCmdBlitImage)d->gdpa(dev, "vkCmdBlitImage");
		barrier = (PFN_vkCmdPipelineBarrier)d->gdpa(dev, "vkCmdPipelineBarrier");
		push = (PFN_vkCmdPushConstants)d->gdpa(dev, "vkCmdPushConstants");
		draw = (PFN_vkCmdDraw)d->gdpa(dev, "vkCmdDraw");
	}
	pthread_mutex_lock(&qcs.lock);
	struct qnv_copy c = qcp[k];
	pthread_mutex_unlock(&qcs.lock);
	if (!c.fb && !c.out_fb)
		return;
	if (qmc_composes(cb) && ql_live()) { // (the picture is Monado's already, or a newer one: quest1_live.c)
		static VkImage seen; // (the render thread's)
		atomic_store(&qs_stream_ns, now_ns());
		qsp_picture(cb, c.nv12, c.nv12 != seen);
		seen = c.nv12;
		return;
	}
	if (qcp_hold(c.nv12)) {
		atomic_store(&qs_stream_ns, now_ns()); // still streaming
		qsp_picture(cb, c.nv12, false);
		return;
	}
	// Each frame is copied once, when vrcompositor takes it first. vrcompositor takes the frame it shows again at each
	// of its own frames until vrlink gives it a newer one, but by then vrlink may have given the buffer back to the
	// decoder, which has only 9: a copy made again later read the newer picture the decoder had written there since,
	// under the old frame's pose, ~65 ms of head motion off in 20 % of the frames (2026-11-13: the whole stream and the
	// HUD jumped whenever the head moved). The output keeps the first copy.
	// A frame composited by Monado (quest1_compose.c) has its picture copied into a buffer of its own that Monado
	// reads, not into vrcompositor's: the copy is kept only where the frame reads it.
	static _Atomic uint64_t copied;
	static _Atomic int copied_to = -1; //!< where: -1 vrcompositor's output, else the stream buffer
	const bool comp = qmc_composes(cb);
	const int was = atomic_load(&copied_to);
	if ((uint64_t)c.nv12 == atomic_load(&copied) && (comp ? was >= 0 && was == qmc_latest() : was < 0)) {
		atomic_store(&qs_stream_ns, now_ns());
		qsp_picture(cb, c.nv12, false);
		return;
	}
	VkFramebuffer target = c.fb ? c.fb : c.out_fb;
	const int sbuf = comp && !c.fb ? qmc_take(&target, c.w, c.h) : -1;
	atomic_store(&copied, (uint64_t)c.nv12);
	atomic_store(&copied_to, sbuf);
	qsp_picture(cb, c.nv12, true); // vrlink's last submit before now (quest1_modifier_pose.c)
	// The whole atlas, texel for texel: the wide views and the insets as the PC sent them. Until 2026-12-22 each inset was
	// made smaller here, to 1.5 times its place in the wide view, with four taps: one texel a pixel for vrcompositor's
	// eye buffers of the time, but 704 texels per unit of tangent for panels that show 943 at the centre, out of 739
	// to 1223 sent: the sharp centre of every stream lost a quarter of its detail and more (issue #140).
	const uint32_t baked = qcp_draw_picture(cb, &c, target, sbuf >= 0, false);
	if (sbuf >= 0)
		qmc_copied(cb, sbuf, baked);
	if (!c.fb) {
		atomic_store(&qcp_frame_w, c.w); // (the insets' push constants: qd_push_insets)
		atomic_store(&qcp_frame_h, c.h);
		atomic_store(&qs_stream_ns, now_ns()); // (quest1_scanout.c: vrcompositor's distortion pass shows it)
		return;
	}
	// The insets' places (vrlink, quest1_views.h) and the level each is read at in the output (its texels per output
	// pixel), before the levels are made: only what the inset pass reads is made.
	struct q1_views views;
	bool insets = qcp_views(&views);
	float lod[2] = {0, 0}, iv[2][4];
	for (int e = 0; insets && e < 2; e++) {
		const float *w = views.wide[e], *r = views.inset[e];
		// the inset is the view above its wide view, as large
		iv[e][0] = w[0], iv[e][1] = w[1] - (w[3] - w[1]), iv[e][2] = w[2], iv[e][3] = w[1];
		float sx = (iv[e][2] - iv[e][0]) * c.w / ((r[2] - r[0]) * c.ow),
		      sy = (iv[e][3] - iv[e][1]) * c.h / ((r[3] - r[1]) * c.oh);
		lod[e] = qcp_log2(sx > sy ? sx : sy);
	}
	// The smaller levels: Steam Link's foveated insets (a narrow field at 1024x1024) come out ~1.8 times smaller in
	// the output; read at one level, their detail would alias. Only the insets are read at those levels (the wide
	// views at the copy's own), and a level only if the inset's level reaches it (textureLod reads the two around
	// it): over the inset rows only and without the unread level, 0.57 ms of GPU a frame instead of 1.47 (median,
	// src/vklayer-steamvr/streambench.c, 2026-11-16).
	uint32_t levels = 1;
	for (int e = 0; insets && e < 2; e++) {
		uint32_t need = (uint32_t)lod[e] + 2; // levels floor(lod) and floor(lod) + 1
		if (need > levels)
			levels = need;
	}
	if (levels > QCP_LEVELS)
		levels = QCP_LEVELS;
	VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
	                          VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
	                          VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, c.img,
	                          {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
	if (levels > 1) {
		VkImageMemoryBarrier bl[2] = {b, b};
		bl[1].srcAccessMask = 0;
		bl[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		bl[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		bl[1].subresourceRange.baseMipLevel = 1;
		bl[1].subresourceRange.levelCount = QCP_LEVELS - 1;
		barrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL,
		        2, bl);
	}
	// each inset's rows, with a margin (the filter's taps stay inside: the blend is gone 1 % from the inset's edge),
	// on a multiple of the smallest level's rows
	const int32_t align = 1 << (QCP_LEVELS - 1);
	int32_t band[2][2];
	for (int e = 0; e < 2; e++) {
		int32_t y0 = insets ? (int32_t)(iv[e][1] * c.h) - 2 * align : 0, y1 = insets ? (int32_t)(iv[e][3] * c.h) + 2 * align : 0;
		y0 = y0 < 0 ? 0 : y0 / align * align;
		y1 = y1 > (int32_t)c.h ? (int32_t)c.h : (y1 + align - 1) / align * align;
		band[e][0] = y0, band[e][1] = y1;
	}
	for (uint32_t l = 1; l < levels; l++) {
		int32_t w = (int32_t)(c.w >> (l - 1));
		VkImageBlit r[2];
		uint32_t n = 0;
		for (int e = 0; e < 2; e++) {
			int32_t y0 = band[e][0] >> (l - 1), y1 = band[e][1] >> (l - 1);
			if (y1 <= y0)
				continue;
			r[n++] = (VkImageBlit){{VK_IMAGE_ASPECT_COLOR_BIT, l - 1, 0, 1}, {{0, y0, 0}, {w, y1, 1}},
			                       {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1}, {{0, y0 / 2, 0}, {w / 2, y1 / 2, 1}}};
		}
		if (n)
			blit(cb, c.img, VK_IMAGE_LAYOUT_GENERAL, c.img, VK_IMAGE_LAYOUT_GENERAL, n, r, VK_FILTER_LINEAR);
		b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		b.subresourceRange.baseMipLevel = l;
		if (l + 1 < levels)
			barrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
	}
	// before vrcompositor reads it: level 0 by the copy pass, the others by the blits
	b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
	b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
	b.subresourceRange.baseMipLevel = 0;
	b.subresourceRange.levelCount = QCP_LEVELS;
	barrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
	        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
	// What vrcompositor reads: each eye's half of the atlas, its inset blended into its wide view (nv12_inset.frag)
	VkRect2D out = {{0, 0}, {c.ow, c.oh}};
	VkRenderPassBeginInfo bo = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, qcs.rp_out, c.out_fb, out, 0, NULL};
	begin(cb, &bo, VK_SUBPASS_CONTENTS_INLINE);
	bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, qcs.pipe2);
	VkViewport vo = {0, 0, (float)c.ow, (float)c.oh, 0, 1};
	viewport(cb, 0, 1, &vo);
	sets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, qcs.pl2, 0, 1, &c.out_set, 0, NULL);
	for (int e = 0; e < 2; e++) {
		struct qcp_inset pc = {{0}};
		VkRect2D half = {{0, (int32_t)(e * c.oh / 2)}, {c.ow, c.oh / 2}};
		if (insets) {
			const float *w = views.wide[e];
			memcpy(pc.place, views.inset[e], sizeof(pc.place));
			memcpy(pc.view, iv[e], sizeof(pc.view));
			pc.lod = lod[e];
			// vrcompositor reads the wide view only (and a row around it, filtering)
			int32_t y0 = (int32_t)(w[1] * c.oh) - 2, y1 = (int32_t)(w[3] * c.oh + 0.5f) + 2;
			half.offset.y = y0 < 0 ? 0 : y0;
			half.extent.height = (uint32_t)((y1 > (int32_t)c.oh ? (int32_t)c.oh : y1) - half.offset.y);
		}
		scissor(cb, 0, 1, &half);
		push(cb, qcs.pl2, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
		draw(cb, 3, 1, 0, 0);
	}
	end(cb);
	atomic_store(&qs_stream_ns, now_ns()); // (quest1_scanout.c: vrcompositor's distortion pass shows it)
}
