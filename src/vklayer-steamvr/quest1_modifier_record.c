// quest1_modifier_record: each stream frame's copy and inset pass, recorded once (frames with black holes held back).
// Part of quest1_modifier.c (included by it, in this order: one translation unit).

//! The share of NV12 image n's luma at black (512 samples spread over the frame), -1 if it is not mapped; which
//! samples are black goes to mask, their luma to luma. Each sample's cache line is cleaned and invalidated first: the
//! decoder wrote the frame behind the CPU's cache.
static float qnv_dark(int n, uint64_t mask[8], uint8_t luma[512])
{
	pthread_mutex_lock(&qdb_lock);
	const uint8_t *y = qnv[n].map;
	uint32_t w = qnv[n].w, h = qnv[n].h;
	size_t len = qnv[n].map_len;
	pthread_mutex_unlock(&qdb_lock);
	size_t pitch = (w + 127u) & ~(size_t)127u; // venus's rows
	if (!y || !w || !h || pitch * h > len)
		return -1;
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
	unsigned dark = 0;
	memset(mask, 0, 8 * sizeof(uint64_t));
	for (unsigned i = 0; i < ROWS * COLS; i++) {
		luma[i] = *at[i];
		if (luma[i] <= 28) { // video range: black is 16
			dark++;
			mask[i / 64] |= 1ull << (i % 64);
		}
	}
	return (float)dark / (ROWS * COLS);
}

//! Whether the samples' luma is mostly one flat bright value (the PC's key green with the room view on).
static bool qcp_flat_bright(const uint8_t luma[512])
{
	unsigned hist[256] = {0};
	for (unsigned i = 0; i < 512; i++)
		hist[luma[i]]++;
	unsigned best = 0;
	for (unsigned v = 100; v < 254; v++) {
		unsigned n = hist[v - 2] + hist[v - 1] + hist[v] + hist[v + 1] + hist[v + 2];
		best = n > best ? n : best;
	}
	return best >= (unsigned)(QCP_FLAT * 512);
}

//! Older pictures shown again (quest1_repeat.h), with qhold.lock
static struct q1_repeat qrep;
static unsigned qrep_count;
static uint64_t qrep_log_ns;

//! Whether the frame of NV12 image nv12 has black holes (the decoded picture), to be left out (above).
static bool qcp_hold(VkImage nv12)
{
	pthread_mutex_lock(&qhold.lock);
	if (nv12 == qhold.last) {
		bool held = qhold.last_held;
		pthread_mutex_unlock(&qhold.lock);
		return held;
	}
	int n = qnv_find(nv12);
	uint64_t mask[8];
	uint8_t luma[512];
	float dark = n >= 0 ? qnv_dark(n, mask, luma) : -1;
	// A frame with black holes (2026-12-03 evening): QCP_FRESH_DARK of the samples black now that were not in the last
	// picture, nearly all of them at the decoder's black (luma <= 18, video range 16). A dark scene (SteamVR's void, a
	// game's night) has darks of 17-28 with noise, and one that stays dark has no fresh black: neither is held. The
	// earlier rule (any frame 80 % dark) froze the stream for up to a second each time the room view went off, as the
	// dark void came back (20:05, four runs of 23-109 frames held).
	unsigned fresh = 0, pure = 0;
	if (dark >= 0 && qhold.picture)
		for (unsigned i = 0; i < 512; i++) {
			bool d = mask[i / 64] >> (i % 64) & 1, was = qhold.pic_mask[i / 64] >> (i % 64) & 1;
			fresh += d && !was;
			pure += d && !was && luma[i] <= 18;
		}
	uint64_t now = now_ns();
	if (dark >= 0 && !q1_repeat_flat(luma, 512)) {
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
	bool black = fresh >= QCP_FRESH_DARK && pure >= QCP_PURE_BLACK * fresh, held = false;
	if (fresh >= QCP_FRESH_DARK && !black && qhold.run == 0) {
		qhold.partly_moved++; // newly dark, not the decoder's black: shown (logged, to see what is left out of the rule)
		if (now - qhold.moved_log_ns > 2000000000ull) {
			time_t t = time(NULL);
			struct tm tm;
			localtime_r(&t, &tm);
			LOG("stream: %02d:%02d:%02d a frame %.0f%% dark (%u samples newly, %u%% of them at the decoder's black): shown "
			    "(%u so far)\n", tm.tm_hour, tm.tm_min, tm.tm_sec, dark * 100, fresh, 100 * pure / fresh, qhold.partly_moved);
			qhold.moved_log_ns = now;
		}
	}
	if (black) {
		held = qhold.run < (qhold.pic_keyed ? QCP_HOLD_KEYED : QCP_HOLD_MAX) && qhold.picture &&
		       now - qhold.picture < QCP_PICTURE_AGE_NS;
		qhold.run++;
		qhold.held += held;
		qhold.held_partly += held && dark < 0.8f;
		qhold.shown += !held;
	} else {
		if (qhold.run) {
			qhold.runs++;
			qhold.runs_long += qhold.run > 16;
			if (qhold.run > 16) {
				// the time of day of each long run, to match against a flash seen worn
				time_t t = time(NULL);
				struct tm tm;
				localtime_r(&t, &tm);
				LOG("stream: %02d:%02d:%02d a run of %d frames with black holes%s\n", tm.tm_hour, tm.tm_min,
				    tm.tm_sec, qhold.run, qhold.run > QCP_HOLD_MAX ? " (its end was shown)" : ", held");
			}
		}
		qhold.run = 0;
		if (dark >= 0 && dark < 0.5f) {
			qhold.picture = now;
			memcpy(qhold.pic_mask, mask, sizeof(mask));
			memcpy(qhold.pic_luma, luma, sizeof(luma));
			qhold.pic_keyed = qcp_flat_bright(luma);
		}
	}
	qhold.last = nv12;
	qhold.last_held = held;
	if (qhold.held != qhold.logged && now - qhold.log_ns > 10000000000ull) {
		LOG("stream: %u frames with black holes left out so far (%u partly black), in %u runs (%u over 16 frames); "
		    "%u such frames shown\n",
		    qhold.held, qhold.held_partly, qhold.runs, qhold.runs_long, qhold.shown);
		qhold.logged = qhold.held;
		qhold.log_ns = now;
	}
	pthread_mutex_unlock(&qhold.lock);
	return held;
}

static void qsp_picture(VkCommandBuffer cb, VkImage image, bool fresh); // quest1_modifier_pose.c
// quest1_compose.c: the picture composited by Monado
static bool qmc_composes(VkCommandBuffer cb);
static int qmc_take(VkFramebuffer *fb);
static void qmc_copied(int s);
static int qmc_latest(void);

//! A stream buffer's rows (quest1_compose.c): the atlas rows the copy writes, packed one after the other. Monado reads
//! the buffer only through the coordinates the layer sends with each frame, so the rows nothing reads are left out:
//! each inset's own view holds only its tile (~530 of its 1024 rows), 1024x~3150 instead of 1024x4096, ~3.8 MB less a
//! buffer (2026-12-04). Atlas rows [a0, a1) are at row p0 of the buffer, h rows in all.
struct qmc_pack
{
	uint32_t fw, fh; //!< the frame (atlas) it was made for
	uint32_t h;      //!< the buffer's rows
	int n;
	int32_t a0[4], a1[4], p0[4];
};

//! The pack for a frame of fw x fh with these tiles (qcp_tiles; tiles false: the whole frame, as is). Each half: its
//! wide view's rows with QCP_EDGE around them (as qcp_record writes them) and 4 more, and its tile's with room for it
//! to grow by 16 rows (vrlink's insets keep their places; a change beyond that makes new buffers).
static void qmc_pack_make(struct qmc_pack *pk, uint32_t fw, uint32_t fh, bool tiles, const int32_t tile[2][4],
                          const float tview[2][4])
{
	memset(pk, 0, sizeof(*pk));
	pk->fw = fw, pk->fh = fh;
	int32_t a0[4], a1[4];
	int n = 0;
	for (int e = 0; tiles && e < 2; e++) {
		// (4 rows more each side: the views are floats, a row off must not make new buffers)
		int32_t y0 = (int32_t)(tview[e][3] * fh) - QCP_EDGE - 4, y1 = (int32_t)((2 * tview[e][3] - tview[e][1]) * fh) + QCP_EDGE + 4;
		a0[n] = y0 < 0 ? 0 : y0;
		a1[n] = y1 > (int32_t)fh ? (int32_t)fh : y1;
		n++;
		int32_t t0 = tile[e][1] - QCP_EDGE, t1 = tile[e][1] + tile[e][3] + QCP_EDGE + 16;
		const int32_t vend = (int32_t)(tview[e][3] * fh); // (the inset's view ends where its wide view begins)
		a0[n] = t0 < 0 ? 0 : t0;
		a1[n] = t1 > vend ? vend : t1;
		n++;
	}
	if (!n) {
		a0[0] = 0, a1[0] = (int32_t)fh;
		n = 1;
	}
	// sorted by start, overlapping ones merged
	for (int i = 1; i < n; i++)
		for (int j = i; j > 0 && a0[j] < a0[j - 1]; j--) {
			int32_t t = a0[j]; a0[j] = a0[j - 1]; a0[j - 1] = t;
			t = a1[j]; a1[j] = a1[j - 1]; a1[j - 1] = t;
		}
	int32_t p = 0;
	for (int i = 0; i < n; i++) {
		if (a1[i] <= a0[i])
			continue;
		if (pk->n && a0[i] <= pk->a1[pk->n - 1]) {
			if (a1[i] > pk->a1[pk->n - 1]) {
				p += a1[i] - pk->a1[pk->n - 1];
				pk->a1[pk->n - 1] = a1[i];
			}
			continue;
		}
		pk->a0[pk->n] = a0[i], pk->a1[pk->n] = a1[i], pk->p0[pk->n] = p;
		p += a1[i] - a0[i];
		pk->n++;
	}
	pk->h = ((uint32_t)p + 31u) & ~31u;
}

//! Atlas row y's offset in the buffer (its row there: y - the offset), or INT32_MIN when the pack leaves it out.
static int32_t qmc_pack_dy(const struct qmc_pack *pk, int32_t y)
{
	for (int i = 0; i < pk->n; i++)
		if (y >= pk->a0[i] && y < pk->a1[i])
			return pk->a0[i] - pk->p0[i];
	return INT32_MIN;
}

//! Whether atlas rows [y0, y1) are in the pack, in one piece.
static bool qmc_pack_has(const struct qmc_pack *pk, int32_t y0, int32_t y1)
{
	for (int i = 0; i < pk->n; i++)
		if (y0 >= pk->a0[i] && y1 <= pk->a1[i])
			return true;
	return y1 <= y0;
}

//! Whether a frame of fw x fh with these tiles can be copied into buffers packed as pk.
static bool qmc_pack_fits(const struct qmc_pack *pk, uint32_t fw, uint32_t fh, bool tiles, const int32_t tile[2][4],
                          const float tview[2][4])
{
	if (pk->fw != fw || pk->fh != fh)
		return false;
	if (!tiles)
		return pk->n == 1 && pk->a0[0] == 0 && pk->a1[0] == (int32_t)fh;
	for (int e = 0; e < 2; e++) {
		if (!qmc_pack_has(pk, tile[e][1] - QCP_EDGE, tile[e][1] + tile[e][3] + QCP_EDGE))
			return false;
		int32_t y0 = (int32_t)(tview[e][3] * fh) - QCP_EDGE, y1 = (int32_t)((2 * tview[e][3] - tview[e][1]) * fh) + QCP_EDGE;
		if (!qmc_pack_has(pk, y0 < 0 ? 0 : y0, y1 > (int32_t)fh ? (int32_t)fh : y1))
			return false;
	}
	return true;
}

static bool qmc_pack_get(int s, struct qmc_pack *out); // quest1_compose.c: the pack of stream buffer s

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
	const int sbuf = comp && !c.fb ? qmc_take(&target) : -1;
	atomic_store(&copied, (uint64_t)c.nv12);
	atomic_store(&copied_to, sbuf);
	qsp_picture(cb, c.nv12, true); // vrlink's last submit before now (quest1_modifier_pose.c)
	struct qmc_pack pk; // a stream buffer: its rows packed (qmc_pack_make)
	const bool packed = sbuf >= 0 && qmc_pack_get(sbuf, &pk);
	VkRect2D area = {{0, 0}, {c.w, packed ? pk.h : c.h}};
	VkRenderPassBeginInfo bi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, NULL, qcs.rp, target, area, 0, NULL};
	begin(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
	bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, qcs.pipe);
	VkViewport v = {0, 0, (float)c.w, (float)c.h, 0, 1};
	viewport(cb, 0, 1, &v);
	sets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, qcs.pl, 0, 1, &c.set, 0, NULL);
	// With the insets blended in vrcompositor's distortion pass (qcp_inset_in_distortion), the wide views only (and a
	// few rows around them, read at their edges), then each inset made smaller into its tile, in its own view's place
	// (nv12_down.frag): the distortion pass reads a tile with one tap. The layer's passes take ~0.9 ms of GPU a frame
	// this way, 2.6 with the output pass and its levels (2026-12-03, tools/headset-dev/streamsim.cpp at 710 MHz).
	struct q1_views tv;
	int32_t tile[2][4];
	float tview[2][4];
	const bool tiles = !c.fb && qcs.pipe3 && qcp_views(&tv) && qcp_tiles(&tv, c.w, c.h, tile, tview);
	for (int e = 0; e < (tiles ? 2 : 1); e++) {
		VkRect2D rows = area;
		if (tiles) { // the wide view below the inset view
			int32_t y0 = (int32_t)(tview[e][3] * c.h) - QCP_EDGE, y1 = (int32_t)((2 * tview[e][3] - tview[e][1]) * c.h) + QCP_EDGE;
			y0 = y0 < 0 ? 0 : y0;
			y1 = y1 > (int32_t)c.h ? (int32_t)c.h : y1;
			rows.offset.y = y0;
			rows.extent.height = (uint32_t)(y1 > y0 ? y1 - y0 : 0);
		}
		if (!packed) {
			scissor(cb, 0, 1, &rows);
			draw(cb, 3, 1, 0, 0);
			continue;
		}
		// in a packed buffer, each piece of these rows at its own place: the frame drawn shifted up, cut to the piece
		for (int i = 0; i < pk.n; i++) {
			int32_t y0 = rows.offset.y > pk.a0[i] ? rows.offset.y : pk.a0[i];
			int32_t y1 = rows.offset.y + (int32_t)rows.extent.height;
			y1 = y1 < pk.a1[i] ? y1 : pk.a1[i];
			if (y1 <= y0)
				continue;
			const int32_t dy = pk.a0[i] - pk.p0[i];
			VkViewport pv = {0, (float)-dy, (float)c.w, (float)c.h, 0, 1};
			VkRect2D pr = {{0, y0 - dy}, {c.w, (uint32_t)(y1 - y0)}};
			viewport(cb, 0, 1, &pv);
			scissor(cb, 0, 1, &pr);
			draw(cb, 3, 1, 0, 0);
		}
	}
	if (tiles) {
		bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, qcs.pipe3);
		sets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, qcs.pl3, 0, 1, &c.set, 0, NULL);
		for (int e = 0; e < 2; e++) {
			const int32_t dy = packed ? qmc_pack_dy(&pk, tile[e][1]) : 0;
			if (dy == INT32_MIN || (packed && !qmc_pack_has(&pk, tile[e][1], tile[e][1] + tile[e][3])))
				continue; // (the insets moved since the buffers were made: qmc_want makes new ones)
			VkViewport tv_ = {(float)tile[e][0], (float)(tile[e][1] - dy), (float)tile[e][2], (float)tile[e][3], 0, 1};
			VkRect2D ts = {{tile[e][0], tile[e][1] - dy}, {(uint32_t)tile[e][2], (uint32_t)tile[e][3]}};
			viewport(cb, 0, 1, &tv_);
			scissor(cb, 0, 1, &ts);
			// the inset's texels per pixel of the tile, and the taps' offset over that footprint
			float sx = (tview[e][2] - tview[e][0]) * c.w / tile[e][2], sy = (tview[e][3] - tview[e][1]) * c.h / tile[e][3];
			float st = sx > sy ? sx : sy, o = st <= 2 ? (st > 1 ? (st - 1) * 0.5f : 0) : st * 0.25f;
			struct qcp_down pc = {{tview[e][0], tview[e][1], tview[e][2], tview[e][3]}, {o / c.w, o / c.h}};
			push(cb, qcs.pl3, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
			draw(cb, 3, 1, 0, 0);
		}
	}
	end(cb);
	if (sbuf >= 0)
		qmc_copied(sbuf);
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
