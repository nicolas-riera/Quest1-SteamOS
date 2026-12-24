// quest1_eyerect: only the parts of an eye that vrcompositor draws are cleared.
// Part of quest1_scanout.c (included by it, after quest1_hud.c: one translation unit with quest1_compat.c).
//
// With a picture under it that Monado reads itself (Steam Link VR's, quest1_compose.c; SteamVR's surroundings, quest1_backdrop.c) an
// eye's buffer holds the panels, the controllers and the laser, on nothing. Clearing the whole of it, its colour and its depth, 5 million
// pixels a frame, was most of what vrcompositor's GPU did: 3 ms of a frame at 104 Hz (2026-12-24, docs/performance.md; skipping every
// draw changed nothing). RenderMode=Direct (holo-frame-mode.sh): each clear is written to memory, and a pass that clears nothing costs
// nothing, however large.
//
// So the eye's first pass clears nothing. The colour is cleared where the buffer still holds something of its own last frame; the depth
// there too, and just before a draw, where it goes and was not cleared yet (quest1_eyerect.h). A draw whose place is not known has all of it cleared
// first: the picture is always the one SteamVR meant. (Until later that day: one rectangle around everything, guessed from the last frame's.)
// "wholeeye" in /tmp/quest1-layer turns it off.

#include "quest1_eyerect.h"

static bool qer_off(void); // quest1_backdrop.c

static struct
{
	pthread_mutex_t lock;
	struct qer_buf buf[QD_MAX_IMAGES][2]; //!< each image's two eyes
	bool fresh[QD_MAX_IMAGES][2];         //!< no eye was begun in it since the image was reserved
	struct q1d_stream_half over[QD_MAX_IMAGES][2]; //!< with a stream's picture: where the frame's draws are (cells, ncover)
	VkClearValue depth;                   //!< what vrcompositor clears its depth to
	_Atomic unsigned n_part, n_whole, n_calls;
	_Atomic unsigned long long n_color, n_depth; //!< cells cleared
} qer = {PTHREAD_MUTEX_INITIALIZER};

//! The buffers go, or something else draws into them: nothing is known of them.
static void qer_reset(void)
{
	pthread_mutex_lock(&qer.lock);
	memset(qer.buf, 0, sizeof(qer.buf));
	memset(qer.fresh, 0, sizeof(qer.fresh));
	pthread_mutex_unlock(&qer.lock);
}

//! A whole picture goes into the buffer that `half` is the image of (the distortion pass over it, or a copy): nothing is known of it until
//! an eye clears all of it. Kept as known, the next panels over a stream had the old picture around them (review, 2026-12-24).
static void qer_overwritten(VkImage half)
{
	pthread_mutex_lock(&qs_twin_lock);
	const struct qd_swapchain *sc = qs_direct_scs[0];
	int idx = -1, eye = 0;
	for (uint32_t i = 0; sc && i < sc->count && i < QD_MAX_IMAGES && idx < 0; i++)
		for (int e = 0; e < 2; e++)
			if (sc->half_image[e][i] == half)
				idx = (int)i, eye = e;
	pthread_mutex_unlock(&qs_twin_lock);
	if (idx < 0)
		return;
	pthread_mutex_lock(&qer.lock);
	qer.buf[idx][eye].known = false;
	pthread_mutex_unlock(&qer.lock);
}

//! Swapchain image idx gets a frame. Not `fresh`: it was given out before and its frame never came, whatever was recorded for it.
static void qer_reserved(int idx, bool fresh)
{
	if (idx < 0 || idx >= QD_MAX_IMAGES)
		return;
	pthread_mutex_lock(&qer.lock);
	for (int e = 0; e < 2; e++) {
		if (!fresh)
			qer.buf[idx][e].known = false;
		qer.fresh[idx][e] = true;
		memset(&qer.over[idx][e], 0, sizeof(qer.over[idx][e]));
		qer.over[idx][e].ncover = Q1D_COVER_ALL;
	}
	pthread_mutex_unlock(&qer.lock);
}

//! An eye's first pass of a frame, into its buffer of image idx. `part`: the frame holds only what lies over another picture. True: it is
//! to begin without clearing, and qer_begun comes next; false: as SteamVR asked, all of it cleared.
static bool qer_eye_start(int idx, int e, bool part, const VkClearValue *depth)
{
	bool load = false;
	pthread_mutex_lock(&qer.lock);
	if (idx >= 0 && idx < QD_MAX_IMAGES && e >= 0 && e <= 1) {
		struct qer_buf *b = &qer.buf[idx][e];
		if (part && depth && !qer_off() && qs_scene_w <= 2048 && qs_scene_h <= 2048) {
			load = b->known && qer.fresh[idx][e];
			qer.over[idx][e].ncover = 0;
			qer.depth = *depth;
			b->known = true;
			b->depth = qer_none();
			if (!load) {
				b->held = qer_none();
				qer_add(&b->depth, (struct qhr){0, 0, (int)qs_scene_w, (int)qs_scene_h}, (int)qs_scene_w, (int)qs_scene_h);
			}
			atomic_fetch_add(load ? &qer.n_part : &qer.n_whole, 1);
		} else {
			b->known = false;
			qer.over[idx][e].ncover = Q1D_COVER_ALL;
		}
		qer.fresh[idx][e] = false;
	}
	pthread_mutex_unlock(&qer.lock);
	return load;
}

static PFN_vkCmdClearAttachments qer_clear_fn(VkCommandBuffer cb)
{
	static PFN_vkCmdClearAttachments clear;
	struct device *d = device_of(cb);
	if (!clear)
		clear = (PFN_vkCmdClearAttachments)d->gdpa(d->handle, "vkCmdClearAttachments");
	return clear;
}

//! In an open pass over the eye: the depth of its cells c, and nothing beside them (other draws may have theirs there)
static void qer_clear_depth(VkCommandBuffer cb, struct qer_cells c)
{
	const PFN_vkCmdClearAttachments clear = qer_clear_fn(cb);
	atomic_fetch_add(&qer.n_depth, qer_count(&c));
	pthread_mutex_lock(&qer.lock);
	const VkClearAttachment ca = {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, qer.depth};
	pthread_mutex_unlock(&qer.lock);
	struct qhr r[16];
	VkClearRect cr[16];
	for (unsigned n; (n = qer_take(&c, (int)qs_scene_w, (int)qs_scene_h, r, 16)) > 0;) {
		for (unsigned i = 0; i < n; i++)
			cr[i] = (VkClearRect){{{r[i].x0, r[i].y0}, {(uint32_t)(r[i].x1 - r[i].x0), (uint32_t)(r[i].y1 - r[i].y0)}}, 0, 1};
		clear(cb, 1, &ca, n, cr);
		atomic_fetch_add(&qer.n_calls, 1);
	}
}

//! The pass that qer_eye_start had begin without clearing is open: what the buffer still holds of its own last frame goes, and the depth
//! there and around, where this frame's draws will most likely be: one clear for all of it.
static void qer_begun(VkCommandBuffer cb, int idx, int e)
{
	pthread_mutex_lock(&qer.lock);
	const int w = (int)qs_scene_w, h = (int)qs_scene_h;
	struct qer_buf *b = &qer.buf[idx][e];
	struct qhr r[QER_FEW];
	VkClearRect cr[QER_FEW];
	const unsigned n = qer_few(qer_grown(&b->held, w, h), w, h, r);
	b->held = qer_none();
	for (unsigned i = 0; i < n; i++) {
		cr[i] = (VkClearRect){{{r[i].x0, r[i].y0}, {(uint32_t)(r[i].x1 - r[i].x0), (uint32_t)(r[i].y1 - r[i].y0)}}, 0, 1};
		qer_add(&b->depth, r[i], w, h);
	}
	const unsigned cells = qer_count(&b->depth);
	const VkClearAttachment ca[2] = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, {.color = {.float32 = {0, 0, 0, 0}}}},
	                                 {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, qer.depth}};
	pthread_mutex_unlock(&qer.lock);
	if (!n)
		return;
	atomic_fetch_add(&qer.n_color, cells);
	atomic_fetch_add(&qer.n_depth, cells);
	atomic_fetch_add(&qer.n_calls, 1);
	qer_clear_fn(cb)(cb, 2, ca, n, cr);
}

//! Before a draw into the cells `at` (NULL: not known where) of the eye's open pass: the depth is cleared where it goes, and the buffer holds
//! something there from now on. `color` false: it is not drawn into the eye's buffer, only against its depth.
static void qer_draw(VkCommandBuffer cb, int idx, int e, const struct qer_cells *at, bool color)
{
	const int w = (int)qs_scene_w, h = (int)qs_scene_h;
	struct qer_cells c = at ? *at : qer_none();
	if (!at)
		qer_add(&c, (struct qhr){0, 0, w, h}, w, h);
	pthread_mutex_lock(&qer.lock);
	struct qer_buf *b = &qer.buf[idx][e];
	if (color)
		qer_or(&b->held, &c);
	const bool any = qer_sub(&c, &b->depth);
	qer_or(&b->depth, &c);
	pthread_mutex_unlock(&qer.lock);
	if (any)
		qer_clear_depth(cb, c);
}

//! With a stream's picture under the frame: where an eye's draws are, for Monado (quest1_compose.c)
static void qer_cover(int idx, int e, struct q1d_stream_half *out)
{
	out->ncover = Q1D_COVER_ALL;
	if (idx < 0 || idx >= QD_MAX_IMAGES)
		return;
	pthread_mutex_lock(&qer.lock);
	out->ncover = qer.over[idx][e].ncover;
	memcpy(out->cells, qer.over[idx][e].cells, sizeof(out->cells));
	pthread_mutex_unlock(&qer.lock);
}

//! Logged with the backdrop's statistics.
static void qer_stats(void)
{
	const unsigned p = atomic_exchange(&qer.n_part, 0), w = atomic_exchange(&qer.n_whole, 0), n = atomic_exchange(&qer.n_calls, 0);
	const unsigned long long c = atomic_exchange(&qer.n_color, 0), z = atomic_exchange(&qer.n_depth, 0);
	const double eye = (double)((qs_scene_w + 31) / 32) * ((qs_scene_h + 31) / 32);
	if (p || w)
		LOG("eyes' buffers in 5 s: %u in part, %u whole; of the former %.0f %% of the colour cleared and %.0f %% of the depth, in %.1f clears\n", p, w,
		    p ? 100.0 * (double)c / (p * eye) : 0, p ? 100.0 * (double)z / (p * eye) : 0, p ? (double)n / p : 0);
}
