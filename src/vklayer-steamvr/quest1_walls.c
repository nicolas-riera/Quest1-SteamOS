// quest1_walls: SteamVR's play area bounds taken out of vrcompositor's eyes, for the copy of an app's or a stream's picture (quest1_walls_draw.c).
// Part of quest1_scanout.c (included by quest1_scanout_cmds.c, after quest1_backdrop.c: one translation unit with quest1_compat.c).
//
// Near an edge of the play area SteamVR draws its walls over the app: 45 meshes an eye, lines all over the view. An app's picture goes to
// Monado by itself (quest1_appcopy.c), and the eyes hold what lies over it. With the walls that was something everywhere: vrcompositor filled
// two more pictures, and Monado's warp read two instead of one. Beat Saber at 72 Hz: 0.8 -> 3.3 ms and 2.1 -> 4.3 ms of GPU, 67-71 -> 36
// frames a second (2026-12-24, docs/quest-games.md "The play area's walls").
//
// Now their draws are noted as vrcompositor records them and left out, and made again at the submit over the app's picture, in the pass that
// copies it. The eyes then hold nothing, as without walls.
//
// Steam Link VR's picture the same way (2026-12-24; its frames had the walls' cost too: Monado's warp 5.2 ms of GPU instead of 3.0, and ~3 ms more of
// vrcompositor's). Its copy is in vrcompositor's own commands (qcp_record), so the walls are drawn right after them, into each wide view and each
// sharp inset. A frame that shows a picture again has them already: quest1_walls.h, "a stream's pictures". A picture that the PC keys for the room
// view carries them when its copy took the key out (qmc_baked): it is a layer with an alpha then, and so are the walls over it. While its
// colour is still the key, Monado would make the lines transparent, or tint them: those are vrcompositor's.
//
// The walls keep people from hitting real ones. Twice a replacement of them drew nothing and nobody had looked (docs/streaming.md, "The play
// area's bounds are SteamVR's again"). So vrcompositor draws them itself as long as anything is not as known: SteamVR's shaders by their code,
// the pipeline's state, the uniforms, the way from their room to the picture's (quest1_walls.h), a copy in each of the frames before. A frame
// whose copy then does not come shows the last picture, which has them, and the next ones are vrcompositor's again.
// So does a stream that waits, or a game that loads: its last picture has them where they were (Q1W_OLD_NS).

#include "quest1_walls.h"

#define QW_LISTS 4 // command buffers with walls on their way to a submit

static struct
{
	pthread_mutex_t lock;
	struct q1w_list l[QW_LISTS];
	struct q1w_room room;
	struct q1w_age app; //!< the game's picture
	unsigned frames, meshes, own, odd, failed; //!< for the log
	const char *unfit;                         //!< why the last frame could not have carried them
	float deg, m;                              //!< how far the last frame's way is from none
	float view[2][16];                         //!< the eyes' views in the last frame with walls, and when
	uint64_t view_ns[2];
	float turned, moved;                       //!< how far the eye went from there to this frame's
} qw = {PTHREAD_MUTEX_INITIALIZER};
static _Atomic unsigned qw_noted; //!< lists in use: none almost always

static uint8_t qd_pipeline_walls(VkPipeline p); // quest1_compat_pipelines.c
static bool qmc_walls_carried(void);             // quest1_compose.c
static void ql_buffer_gone(VkBuffer b);           // quest1_live.c
static void qkd_gone(uint64_t handle);            // quest1_ctrls_draw.c

//! Call with qw.lock held.
static struct q1w_list *qw_find(VkCommandBuffer cb)
{
	for (int i = 0; i < QW_LISTS; i++)
		if (qw.l[i].cb == (uint64_t)cb)
			return &qw.l[i];
	return NULL;
}

//! Call with qw.lock held.
static void qw_free(struct q1w_list *l)
{
	l->cb = 0;
	atomic_fetch_sub(&qw_noted, 1);
}

//! vkBeginCommandBuffer: what was noted in it was never submitted
static void qw_cb_begin(VkCommandBuffer cb)
{
	if (!atomic_load(&qw_noted))
		return;
	pthread_mutex_lock(&qw.lock);
	struct q1w_list *l = qw_find(cb);
	if (l)
		qw_free(l);
	pthread_mutex_unlock(&qw.lock);
}

//! A write into b recorded in cb: a mesh drawn from it before would be drawn with the new contents
static void qw_written(VkCommandBuffer cb, VkBuffer b)
{
	ql_buffer_gone(b);
	qkd_gone((uint64_t)b);
	if (!atomic_load(&qw_noted))
		return;
	pthread_mutex_lock(&qw.lock);
	struct q1w_list *l = qw_find(cb);
	if (l && !l->stale)
		l->stale = q1w_reads(l, (uint64_t)b);
	pthread_mutex_unlock(&qw.lock);
}

//! vkCmdBindIndexBuffer, as the driver gets it
static void qw_index(VkCommandBuffer cb, VkBuffer b, VkDeviceSize off, VkIndexType t)
{
	if (!qs_scene_w)
		return;
	pthread_mutex_lock(&qs_cbst_lock);
	typeof(qs_cbst[0]) *e = qs_cbst_get(cb, true);
	e->ib = (uint64_t)b;
	e->ib_off = off;
	e->ib_type = t;
	pthread_mutex_unlock(&qs_cbst_lock);
}

//! What the draw about to be made reads as uniforms, from what vrcompositor last wrote there (rm_buf). False: not known.
static bool qw_uniforms(VkCommandBuffer cb, float vs[Q1W_UNIFORMS], float fs[Q1W_UNIFORMS])
{
	const VkDeviceSize size = Q1W_UNIFORMS * sizeof(float);
	const struct rm_cb *c = rm_get(cb);
	if (!c || !c->slot[0].orig || c->slot[0].dyn)
		return false;
	bool have[2] = {false, false};
	pthread_mutex_lock(&rm_lock);
	const struct rm_set *s = rm_set_find(c->slot[0].orig);
	for (uint32_t k = 0; s && !s->bad && k < s->nbuf; k++) {
		const int i = s->buf[k].binding == 0 ? 0 : s->buf[k].binding == 4 ? 1 : -1;
		if (i < 0 || s->buf[k].elem || s->buf[k].type != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER || s->buf[k].range < size)
			continue; // (VK_WHOLE_SIZE is more than any)
		const struct rm_buf *b = rm_buf_find(s->buf[k].b);
		if (b && rm_buf_valid(b, s->buf[k].off, size)) {
			memcpy(i ? fs : vs, b->shadow + s->buf[k].off, size);
			have[i] = true;
		}
	}
	pthread_mutex_unlock(&rm_lock);
	return have[0] && have[1];
}

//! Before an indexed draw: true when it is one of the walls' and goes with the picture, not into the eye.
static bool qw_draw(VkCommandBuffer cb, uint32_t n, uint32_t instances, uint32_t first, int32_t base, uint32_t first_instance)
{
	if (!qs_scene_w)
		return false;
	pthread_mutex_lock(&qs_cbst_lock);
	const typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	const bool ours = e && e->walls && e->in_run && e->redirect && e->compose && e->eye >= 0 && e->eye <= 1 &&
	                  !(e->own && qs_covered(e->idx, 1u << e->eye));
	const int eye = ours ? e->eye : 0;
	const bool link = ours && !e->own;
	struct q1w_draw d = {.n = n, .first = first, .base = base};
	if (ours) {
		d.kind = e->walls;
		d.vb = e->vb;
		d.vb_off = e->vb_off;
		d.ib = e->ib;
		d.ib_off = e->ib_off;
		d.index_type = (uint32_t)e->ib_type;
	}
	pthread_mutex_unlock(&qs_cbst_lock);
	if (!ours)
		return false;
	float vs[Q1W_UNIFORMS], fs[Q1W_UNIFORMS];
	struct qbd_cam cam = {{0}};
	const char *why = !d.vb || !d.ib                              ? "its buffers"
	                  : instances != 1 || first_instance          ? "its instances"
	                  : !qw_uniforms(cb, vs, fs)                  ? "where its uniforms are"
	                  : !qbd_cam_from(&cam, vs)                   ? "its camera"
	                  : !q1w_mesh_from(&d.m, vs, fs)              ? "its uniforms"
	                                                              : NULL;
	if (!why) {
		pthread_mutex_lock(&qbm_lock);
		const struct qbm *m = d.vb_off == 0 ? qbm_find(d.vb) : NULL;
		d.boxed = m && m->known;
		if (d.boxed) {
			memcpy(d.lo, m->lo[0], sizeof(d.lo));
			memcpy(d.hi, m->hi[0], sizeof(d.hi));
		}
		pthread_mutex_unlock(&qbm_lock);
	}
	const uint64_t t = now_ns();
	pthread_mutex_lock(&qw.lock);
	struct q1w_list *l = qw_find(cb);
	if (!l && !why) {
		for (int i = 0; i < QW_LISTS && !l; i++)
			if (!qw.l[i].cb)
				l = &qw.l[i];
		for (int i = 0; i < QW_LISTS && !l; i++)
			if (t - qw.l[i].ns > 1000000000ull) { // (its command buffer was never submitted)
				l = &qw.l[i];
				qw_free(l);
			}
		if (l) {
			memset(l, 0, offsetof(struct q1w_list, d));
			l->cb = (uint64_t)cb;
			l->ns = t;
			l->link = link;
			l->take = q1w_ready(&qw.room, t) && (link ? qmc_walls_carried() : q1w_carried(qw.app.ns, t)); // (qw.lock, then qmc.lock: never the other way)
			atomic_fetch_add(&qw_noted, 1);
		}
	}
	if (!why && (!l || l->n[eye] == Q1W_DRAWS))
		why = "there are too many";
	bool take = false;
	if (!why) {
		if (!l->cam[eye]) {
			l->cam[eye] = true;
			l->eye[eye] = cam;
			l->px[eye] = cam.proj[0] * 0.5f * (float)qs_scene_w;
		}
		l->d[eye][l->n[eye]++] = d;
		take = l->take;
	}
	qw.meshes += take;
	qw.own += !take;
	qw.odd += why != NULL;
	pthread_mutex_unlock(&qw.lock);
	static int logged;
	if (why && logged++ < 8)
		LOG("the play area's walls: a mesh of %u indices left to vrcompositor: %s\n", n, why);
	return take;
}

//! The game's picture of a frame at its submit
static void qw_app_picture(const float clip[12])
{
	pthread_mutex_lock(&qw.lock);
	const bool was = q1w_carried(qw.app.ns, now_ns());
	q1w_aged(&qw.app, clip, now_ns());
	const bool young = q1w_carried(qw.app.ns, now_ns());
	pthread_mutex_unlock(&qw.lock);
	static int logged;
	if (was != young && logged++ < 20)
		LOG("the play area's walls: the game's picture %s\n", young ? "follows the head again" : "stays where it was: vrcompositor draws them");
}

//! At the submit of cb, whose picture is (`can`) copied into a buffer that can carry them: its walls, and where they lie in each of the n parts
//! of the halves' pictures `p` (n 0: a picture shown again, only looked at). NULL: none, or vrcompositor drew them.
static const struct q1w_list *qw_over(VkCommandBuffer cb, const struct q1w_pic p[2], struct q1w_part *part, uint32_t n, bool can)
{
	if (!atomic_load(&qw_noted))
		return NULL;
	const uint64_t t = now_ns();
	const struct q1w_list *out = NULL;
	pthread_mutex_lock(&qw.lock);
	const struct q1w_list *l = qw_find(cb);
	float way[2][16], at[3] = {0, 0, 0};
	int one = -1;
	bool fit = l && can && !l->stale;
	for (int k = 0; k < 2 && fit; k++) {
		if (!l->n[k])
			continue;
		fit = p[k].have;
		q1w_way(way[k], p[k].pose, l->eye[k].view);
		if (one < 0) {
			qbd_eye_pos(&l->eye[k], at);
			one = k;
		} else {
			fit = fit && q1w_within(way[k], way[one], at, Q1W_SAME_DEG, Q1W_SAME_M);
		}
	}
	static const float nothing[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
	if (one >= 0)
		q1w_apart(way[one], nothing, at, &qw.deg, &qw.m);
	if (l)
		qw.unfit = !can ? "no buffer for them" : l->stale ? "a mesh was written again" : !fit ? "the eyes do not agree" : NULL;
	const bool was = qw.room.known;
	if (l && fit && one >= 0) {
		// (the first frame after some without: nothing to say how the head moves)
		qw.turned = qw.moved = INFINITY;
		if (t - qw.view_ns[one] < Q1W_OLD_NS)
			q1w_apart(l->eye[one].view, qw.view[one], at, &qw.turned, &qw.moved);
		memcpy(qw.view[one], l->eye[one].view, sizeof(qw.view[one]));
		qw.view_ns[one] = t;
		q1w_look(&qw.room, way[one], at, qw.turned, qw.moved, t);
		const float *w = qw.room.known ? qw.room.way : way[one];
		bool ok = true;
		for (uint32_t i = 0; i < n && ok; i++)
			if (l->n[part[i].half])
				ok = q1w_view_from(&part[i], &p[part[i].half], w, l->px[part[i].half]);
		if (!ok) {
			q1w_unfit(&qw.room);
			qw.unfit = "the picture's uniforms";
		} else if (!qw.room.known) {
			qw.unfit = "frames do not agree on their room yet";
		}
		// (a stream's first picture with them is one of a frame that has them already)
		out = ok && (l->take || (l->link && q1w_ready(&qw.room, t))) ? l : NULL;
	} else if (l) {
		q1w_unfit(&qw.room);
	}
	const bool now_known = qw.room.known;
	const float deg = qw.deg, m = qw.m;
	pthread_mutex_unlock(&qw.lock);
	if (was != now_known && one >= 0) {
		static int logged;
		if (logged++ < 20)
			LOG("the play area's walls: %s (%u + %u meshes; their room to the picture's: %.2f degrees, %.3f m)\n",
			    now_known ? "drawn with the picture from the next frame on" : "vrcompositor draws them until frames agree on their room again",
			    l->n[0], l->n[1], deg, m);
	}
	return out;
}

//! The way from the walls' room to the pictures', when it is known
static bool qw_way(float way[16])
{
	pthread_mutex_lock(&qw.lock);
	const bool known = qw.room.known;
	memcpy(way, qw.room.way, sizeof(qw.room.way));
	pthread_mutex_unlock(&qw.lock);
	return known;
}

//! After it: cb is submitted, the picture it shows has its walls (`drawn`) or not
static void qw_done(VkCommandBuffer cb, bool drawn)
{
	if (!atomic_load(&qw_noted))
		return;
	pthread_mutex_lock(&qw.lock);
	struct q1w_list *l = qw_find(cb);
	const bool failed = l && l->take && !drawn, stale = l && l->stale;
	if (failed)
		q1w_failed(&qw.room, now_ns());
	qw.failed += failed;
	qw.frames += l && l->take && drawn;
	if (l)
		qw_free(l);
	pthread_mutex_unlock(&qw.lock);
	static int logged;
	if (failed && logged++ < 20)
		LOG("the play area's walls: a frame's picture could not carry them%s: vrcompositor draws them for a while\n",
		    stale ? " (a mesh was written again)" : "");
}

//! Logged with the others' statistics, every 5 s
static void qw_stats(void)
{
	pthread_mutex_lock(&qw.lock);
	const unsigned f = qw.frames, m = qw.meshes, o = qw.own, odd = qw.odd, bad = qw.failed;
	const char *unfit = qw.unfit;
	const float deg = qw.deg, far = qw.m, turned = qw.turned, moved = qw.moved;
	qw.frames = qw.meshes = qw.own = qw.odd = qw.failed = 0;
	pthread_mutex_unlock(&qw.lock);
	if (f || m || o)
		LOG("the play area's walls in 5 s: %u meshes in the picture of %u frames, %u drawn by vrcompositor (%u not as known), %u frames without; "
		    "last: %s, their room to the picture's %.2f degrees, %.3f m, the head %.2f and %.3f since the frame before\n",
		    m, f, o, odd, bad, unfit ? unfit : "as known", deg, far, turned, moved);
}
