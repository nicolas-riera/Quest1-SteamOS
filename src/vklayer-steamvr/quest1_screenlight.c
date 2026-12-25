// quest1_screenlight: the light of a 2D stream's big screen on SteamVR's surroundings, not worked out anew for every frame.
// Part of quest1_scanout.c (included by quest1_scanout_cmds.c: one translation unit with quest1_compat.c).
//
// Why (2026-12-25, issue #184): with a 2D stream on its big screen SteamVR lights the floor with the screen's picture (dashboard.enableLTCReflections).
// vrcompositor makes that light before the eyes of every frame, whether the picture changed or not, 24 passes and 3 ms of GPU of the 6 to 7 of its
// frame. At 90 Hz the frames then queued up, 22 to 32 ms of them, and each of the stream client's own small batches waited behind the queue: 17 of the
// PC's 60 pictures a second were shown. With the room view on there are no surroundings to light, and it is made all the same.
//
// The light's textures keep what they hold (its passes load them), so a draw left out leaves the light as it was. Now a frame makes one part of it at
// most, all of it in six frames (quest1_screen_light.h), and none with the room view. The eyes read the same textures as ever.
//
// The source's shader is not the light's alone: only the framebuffer whose picture the light's own shaders were seen to follow is taken for it.
// "wholelight" in /tmp/quest1-layer turns it off, to compare.

#include "quest1_screen_light.h"

static const char *qs_drawn_name(VkCommandBuffer cb); // quest1_scanout_cmds.c

//! vrcompositor's render thread's own: it records all of a frame
static __thread struct
{
	VkCommandBuffer cb;
	uint64_t fb;        //!< of the pass that began last
	uint64_t source_fb; //!< the last one drawn with the source's shader
	uint64_t known_fb;  //!< ... that the light's own shaders came after
	bool source;        //!< the draw before was the source's
	bool followed;      //!< the light's own came after the source's
	unsigned parts;     //!< this frame's
	struct q1_light light;
} qsl;
static _Atomic unsigned qsl_frames, qsl_left_out;

//! vkCmdBeginRenderPass
static void qsl_pass(VkCommandBuffer cb, VkFramebuffer fb)
{
	if (qsl.cb != cb)
		qsl.source = false;
	qsl.cb = cb;
	qsl.fb = (uint64_t)fb;
}

//! A draw. True: one of the light's that this frame does without.
static bool qsl_draw(VkCommandBuffer cb, bool indexed, uint32_t n)
{
	if (!qs_scene_w)
		return false;
	const char *name = indexed ? qs_drawn_name(cb) : NULL;
	const enum q1_light_part part = q1_light_part_of(name, qsl.source && qsl.cb == cb, indexed, n);
	if (part == Q1_LIGHT_NONE) {
		qsl.source = false;
		if (name && qbd_is_backdrop(name))
			qsl.light.back_ns = now_ns();
		else if (name && !strncmp(name, "tracked_camera_reprojection", 27))
			qsl.light.room_ns = now_ns();
		return false;
	}
	if (part == Q1_LIGHT_SOURCE && indexed) {
		if (qsl.fb == qsl.known_fb && !qsl.followed)
			qsl.known_fb = 0; // (something else has that framebuffer now)
		qsl.source_fb = qsl.fb;
		qsl.source = qsl.followed = false;
		if (!qsl.fb || qsl.fb != qsl.known_fb)
			return false;
		qsl.source = true;
		qsl.parts = q1_light_frame(&qsl.light, now_ns());
		atomic_fetch_add(&qsl_frames, 1);
	} else if (part != Q1_LIGHT_SOURCE) {
		qsl.source = false;
		qsl.followed = true;
		if (qsl.known_fb != qsl.source_fb) { // (learnt: from the next frame on)
			qsl.known_fb = qsl.source_fb;
			qsl.light = (struct q1_light){.room_ns = qsl.light.room_ns, .back_ns = qsl.light.back_ns};
			qsl.parts = Q1_LIGHT_ALL;
			LOG("the screen's light on the surroundings: a part of it a frame from here on\n");
		}
	}
	if (qsl.parts & part || qsl_is_off)
		return false;
	atomic_fetch_add(&qsl_left_out, 1);
	return true;
}

//! Logged with the backdrop's statistics.
static void qsl_stats(void)
{
	const unsigned f = atomic_exchange(&qsl_frames, 0), l = atomic_exchange(&qsl_left_out, 0);
	if (f)
		LOG("the screen's light: %u frames in 5 s, %.1f of its 24 draws left out in each\n", f, (double)l / f);
}
