// quest1_eyerect: an eye's buffer cleared and stored only where something is drawn (included by quest1_scanout_cmds.c, before
// quest1_backdrop.c; vrcompositor, scene mode).
//
// With a stream's picture or the surroundings of SteamVR's home put under it by Monado, the frame's own buffer holds the dashboard, the
// controllers and the laser, on nothing. Drawing these costs next to nothing; clearing both eyes' colour and depth and storing them
// did: 3.5 of the 4.7 ms of GPU of a frame with Steam's page over a stream (2026-12-24, at 104 Hz, where a frame has 9.6 ms for all).
//
// So an eye's pass covers what the last frame drew, a little more, and what this buffer still holds from its own last frame
// (quest1_eyerect.h): everything around stays transparent as it is. A draw that does not fit in it (a panel that opens, a fast turn, a draw
// whose place is not known) makes the pass the whole eye's before it is recorded: the picture is always the one SteamVR meant.
// "wholeeye" in /tmp/quest1-layer turns it off.

#include "quest1_eyerect.h"

static bool qer_off(void); // quest1_backdrop.c

static struct
{
	pthread_mutex_t lock;
	struct qer_buf buf[QD_MAX_IMAGES][2];
	bool fresh[QD_MAX_IMAGES][2]; //!< its buffer is not drawn into yet in this frame
	struct qer_eye eye[2];
	struct q1d_stream_half over[QD_MAX_IMAGES][2]; //!< with a stream's picture: where the frame's draws are (cover, ncover)
	VkClearValue depth;           //!< what vrcompositor clears its depth to
	_Atomic unsigned n_part, n_whole, n_grown;
	_Atomic unsigned long long px;
} qer = {PTHREAD_MUTEX_INITIALIZER};

//! The buffers go, or something else draws into them: nothing is known of them.
static void qer_reset(void)
{
	pthread_mutex_lock(&qer.lock);
	memset(qer.buf, 0, sizeof(qer.buf));
	memset(qer.fresh, 0, sizeof(qer.fresh));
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

//! An eye's first pass of a frame, into its buffer of image idx: the area it gets instead of the whole eye. `part`: the frame holds only
//! what lies over another picture.
static VkRect2D qer_eye_start(int idx, int e, bool part, const VkClearValue *depth)
{
	const int w = (int)qs_scene_w, h = (int)qs_scene_h;
	struct qhr a = {0, 0, w, h};
	pthread_mutex_lock(&qer.lock);
	if (idx >= 0 && idx < QD_MAX_IMAGES && e >= 0 && e <= 1) {
		if (part && depth && !qer_off()) {
			if (!qer.fresh[idx][e])
				qer.buf[idx][e].known = false;
			a = qer_start(&qer.eye[e], &qer.buf[idx][e], w, h);
			qer.over[idx][e].ncover = 0;
			qer.depth = *depth;
			const bool whole = a.x1 - a.x0 == w && a.y1 - a.y0 == h;
			atomic_fetch_add(whole ? &qer.n_whole : &qer.n_part, 1);
			atomic_fetch_add(&qer.px, (unsigned long long)(a.x1 - a.x0) * (unsigned long long)(a.y1 - a.y0));
		} else {
			qer.buf[idx][e].known = false;
			qer.eye[e].now_known = false;
			qer.over[idx][e].ncover = Q1D_COVER_ALL;
		}
		qer.fresh[idx][e] = false;
	}
	pthread_mutex_unlock(&qer.lock);
	return (VkRect2D){{a.x0, a.y0}, {(uint32_t)(a.x1 - a.x0), (uint32_t)(a.y1 - a.y0)}};
}

//! In an open pass over the whole eye, begun where the frame's only cleared `area`: the depth around it.
static void qer_clear_around(VkCommandBuffer cb, VkRect2D area)
{
	struct device *d = device_of(cb);
	static PFN_vkCmdClearAttachments clear;
	if (!clear)
		clear = (PFN_vkCmdClearAttachments)d->gdpa(d->handle, "vkCmdClearAttachments");
	const struct qhr a = {area.offset.x, area.offset.y, area.offset.x + (int)area.extent.width, area.offset.y + (int)area.extent.height};
	struct qhr r[4];
	const unsigned n = qer_around(a, (int)qs_scene_w, (int)qs_scene_h, r);
	VkClearRect cr[4];
	for (unsigned i = 0; i < n; i++)
		cr[i] = (VkClearRect){{{r[i].x0, r[i].y0}, {(uint32_t)(r[i].x1 - r[i].x0), (uint32_t)(r[i].y1 - r[i].y0)}}, 0, 1};
	pthread_mutex_lock(&qer.lock);
	const VkClearAttachment ca = {VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, qer.depth};
	pthread_mutex_unlock(&qer.lock);
	if (n)
		clear(cb, 1, &ca, n, cr);
}

//! With a stream's picture under the frame: where an eye's draws are, for Monado (quest1_compose.c)
static void qer_cover(int idx, int e, struct q1d_stream_half *out)
{
	out->ncover = Q1D_COVER_ALL;
	if (idx < 0 || idx >= QD_MAX_IMAGES)
		return;
	pthread_mutex_lock(&qer.lock);
	out->ncover = qer.over[idx][e].ncover;
	memcpy(out->cover, qer.over[idx][e].cover, sizeof(out->cover));
	pthread_mutex_unlock(&qer.lock);
}

//! Logged with the backdrop's statistics.
static void qer_stats(void)
{
	const unsigned p = atomic_exchange(&qer.n_part, 0), w = atomic_exchange(&qer.n_whole, 0), g = atomic_exchange(&qer.n_grown, 0);
	const unsigned long long px = atomic_exchange(&qer.px, 0);
	if (p || w)
		LOG("eyes' buffers in 5 s: %u in part, %u whole, %u made whole by a draw; %.0f %% of them cleared and stored\n", p, w, g,
		    100.0 * (double)px / ((double)(p + w) * qs_scene_w * qs_scene_h));
}
