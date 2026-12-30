// quest1_ctrls: the controllers and their laser taken out of vrcompositor's frames, for the layer to draw them itself at each of the panels' vsyncs
// (quest1_ctrls_draw.c). Part of quest1_scanout.c (included by quest1_scanout_cmds.c, after quest1_walls.c: one translation unit with
// quest1_compat.c).
//
// Why (2026-12-25, worn): over a stream, with a menu open, the GPU is full. The stream's pictures and Steam's page are given to Monado by themselves
// and hold the panels' rate; vrcompositor, which comes after them, had 30 frames a second of 90. Its frames held the controllers and the laser, and
// these are what somebody in a menu looks at and moves: "104 holds, but the controllers do not". 2 to 4 ms of GPU a frame cannot be had 104 times a
// second there; the controllers alone can.
//
// - vrcompositor's draws of them are known by where they are: a controller's parts are drawn at the very pose that driver_quest1 gave for that hand, and nothing
//   else is (their texture's mip bias, which a first version went by, is the panels' in some frames). The laser is known by its mesh, a cylinder
//   stretched to the panel it meets. They are noted as it records them (which mesh, which texture, where), and left out of the eyes.
// - Where a part sits in the hand is worked out from the pose that driver_quest1 gave for it (quest1_ctrls_fit.h). A thread then draws it at each
//   vsync from the newest pose, the laser as long as it is from there and its dot where it ends, and gives the picture to Monado, which puts it over everything else (Q1D_CTRLS).
// - vrcompositor draws them itself as long as anything is not as known: another shader or mesh, no pose, a hand too far from its model, an
//   older Monado, an app of the headset's own.
// - Something else of the frame may lie in front of a controller, and the layer's picture goes over the whole frame: it would show through. A panel that may is
//   noted as well, and drawn first, its depth alone (QK_COVERS): the part behind it is hidden, no more. Until that evening vrcompositor drew all of
//   them again for 0.2 s after any such frame: 1 to 15 of 173 with Steam's page in use, and 57 to 91 pictures of the controllers a second for seconds on end.
//   What cannot be drawn so (another shader) still has it do that. (Only looked for in front of a model: the laser ends at the first panel it meets.)
// And when the GPU has no room for them beside the stream's pictures and the warp (q1k_give, quest1_ctrls_fit.h).
// "drawctrls" in /tmp/quest1-layer turns it off.

#include "quest1_ctrls_fit.h"

#define QK_PARTS 24
#define QK_OTHERS 24
#define QK_COVERS 6              //!< panels in front of one, in a frame
#define QK_PANELS 16             //!< ... and those of which one may be
#define QK_COVER_NEAR 0.04f      //!< a hand moves on between two frames: what is this much beside or behind it, of the view and in m, may be in front in the next
#define QK_COVER_BACK 1.02f      //!< a panel is drawn this much further away than it is, or it would hide the laser's dot on it
#define QK_QUADS 12              //!< small quads of a frame, one of which may be a laser's dot
#define QK_LISTS 4
#define QK_COVERED 2             //!< frames in a row with something in front of one, before vrcompositor draws them. (One alone, as a panel opens, had it do so for a
                                 //!< second: 37 a second for 13 % of the time with Steam's page in use)
#define QK_HOLD_NS 200000000ull  //!< ... for so long after the last

//! How a pipeline of SteamVR's puts its result into the eye, for one of the layer's that does the same (qd_ctrls_look)
struct qk_look
{
	uint8_t stride, uv_at; //!< a vertex: its bytes, and where its texture coordinates are (its position comes first)
	uint8_t fades;         //!< the laser's shader, distort_geom_syntheticalpha_ps
	uint8_t cull, front, z_test, z_write, z_op;
	uint8_t blend, src, dst, src_a, dst_a;
	uint8_t bent;          //!< a panel's, distort_geom_curved_vs: no controller's
	uint8_t hides;         //!< of a panel, its depth alone
};

enum qk_kind
{
	QK_MODEL,
	QK_BEAM, //!< the laser
	QK_DOT,  //!< where it ends: `model` places it in the driver's space
	QK_COVER, //!< a panel that hides them: as a dot's
};

struct qk_part
{
	uint64_t vb, ib, vb_off, ib_off, view;
	uint32_t index_type, n, first;
	int32_t base;
	struct qk_look look;
	float colour[4], uv[4], how[4], fade[4]; //!< ctrls.vert's
	float lo[3], hi[3];             //!< the box of its vertices
	float model[12];                //!< in SteamVR's room, in the frame it was noted in; then where it sits in the hand
	float rect[4], far;             //!< where the first eye saw it, and how far its furthest corner was
	uint8_t kind;                   //!< enum qk_kind
	uint8_t hand, eyes;             //!< eyes: a bit for each that vrcompositor drew it in
};

struct qk_list
{
	uint64_t cb, ns;
	bool take;               //!< they are left out of this frame
	uint8_t cams;            //!< the eyes whose camera is known
	uint8_t hands;           //!< the hands with a pose, a bit each,
	float at[2][12];         //!< ... and where they are in the driver's space
	float view[2][12], proj[2][16];
	uint32_t n, others, quads, panels;
	bool part;               //!< the draw that is recorded now is one of theirs
	uint32_t covers;
	struct qk_part p[QK_PARTS];
	struct qk_part c[QK_COVERS]; //!< what hides them
	struct qk_part panel[QK_PANELS]; //!< the first eye's other draws that could; `far`: their nearest corner
	struct qk_part q[QK_QUADS]; //!< what may be a dot, and vrcompositor draws
	struct
	{
		float rect[4], near;
		uint8_t eye;
		uint64_t pipe;
	} other[QK_OTHERS];      //!< what else the frame draws
};

static struct
{
	pthread_mutex_t lock;
	struct qk_list l[QK_LISTS];
	struct q1k_way way;
	struct q1k_seat seat[2]; //!< where each hand's model sits in it,
	struct q1k_ray ray[2];   //!< ... and its laser
	uint64_t dot[4];         //!< textures of quads that were a laser's dot
	unsigned next_dot;
	bool ready;              //!< the last frame's were all as known: the next frame's can be left out
	bool left[QD_MAX_IMAGES]; //!< they are not in the frame of this image
	// for the thread (quest1_ctrls_draw.c)
	struct qk_list now;      //!< the last frame's, `model` where each part sits in the hand; n 0: none are shown
	float eye[2][3];         //!< the eyes from the head's middle
	unsigned covered;        //!< frames in a row with something in front of one
	unsigned frames, taken, held, lost, hidden; //!< for the log
	uint64_t held_ns, held_by; //!< vrcompositor has them since then because of that pipeline's draw
	const char *why;
} qk = {PTHREAD_MUTEX_INITIALIZER};
static _Atomic unsigned qk_noted;     //!< lists in use
static _Atomic uint64_t qk_hold_ns;   //!< something was in front of one, that the layer cannot draw
static _Atomic bool qk_no_covers;     //!< there is no pipeline for one
static _Atomic uint64_t qk_reads;     //!< a bit for (some of) the buffers and views that the thread may read (qk_bit)
static uint64_t qk_bit(uint64_t handle) { return 1ull << ((handle >> 4) * 2654435761u >> 26 & 63); }
static _Atomic uint64_t qk_shown_ns;  //!< the thread gave Monado its last picture
static _Atomic bool qk_gives;         //!< the stream needs what they take: vrcompositor draws them (q1k_give)
static _Atomic uint64_t qk_wanted_ns; //!< the last frame that had some
static _Atomic bool qk_is_off;        // (read with the others, qbd_off)

static struct q1_ctrl_poses *qk_poses(void)
{
	static struct q1_ctrl_poses *page;
	static uint64_t tried;
	static pthread_mutex_t l = PTHREAD_MUTEX_INITIALIZER;
	pthread_mutex_lock(&l);
	if (!page && (!tried || now_ns() - tried > 1000000000ull)) {
		tried = now_ns();
		const int fd = open(Q1_CTRL_POSE_PATH, O_RDWR | O_CLOEXEC);
		struct stat st;
		if (fd >= 0 && fstat(fd, &st) == 0 && st.st_size >= (off_t)sizeof(*page)) {
			void *m = mmap(NULL, sizeof(*page), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
			page = m == MAP_FAILED ? NULL : m;
		}
		if (fd >= 0)
			close(fd);
		if (page && page->version != Q1_CTRL_POSE_VERSION) {
			munmap(page, sizeof(*page));
			page = NULL;
		}
	}
	struct q1_ctrl_poses *const p = page;
	pthread_mutex_unlock(&l);
	return p;
}

static bool qd_ctrls_look(VkPipeline p, struct qk_look *look); // quest1_compat_pipelines.c
static bool qd_ctrls_shown(void);                              // quest1_display_vblank.c
static void qk_wanted(struct device *d);                       // quest1_ctrls_draw.c
static bool ql_live(void);                                     // quest1_live.c
static void qpg_depth(const float *u, const float lo[3], const float hi[3], struct q1_page_other *o); // quest1_pagecut.c

//! Call with qk.lock held.
static struct qk_list *qk_find(VkCommandBuffer cb)
{
	for (int i = 0; i < QK_LISTS; i++)
		if (qk.l[i].cb == (uint64_t)cb)
			return &qk.l[i];
	return NULL;
}

//! Call with qk.lock held: a list for cb's draws, NULL: none free
static struct qk_list *qk_begin(VkCommandBuffer cb, uint64_t t)
{
	struct qk_list *l = qk_find(cb);
	for (int i = 0; i < QK_LISTS && !l; i++)
		if (!qk.l[i].cb || t - qk.l[i].ns > 1000000000ull) { // (its command buffer was never submitted)
			l = &qk.l[i];
			atomic_fetch_add(&qk_noted, l->cb == 0);
			memset(l, 0, offsetof(struct qk_list, p));
			l->cb = (uint64_t)cb;
			l->ns = t;
			struct q1_frame_pose head;
			const struct q1_ctrl_poses *s = qk_poses();
			for (int k = 0; k < 2 && s && q1_frame_get(s, __atomic_load_n(&s->newest, __ATOMIC_ACQUIRE), &head); k++) {
				struct q1_ctrl_pose p;
				if (q1_ctrl_get(s, k, 0, &p) && p.valid) {
					q1_ctrl_at(&p, head.at_ns, l->at[k]);
					l->hands |= (uint8_t)(1u << k);
				}
			}
			l->take = !atomic_load(&qk_is_off) && qk.ready && ns_since(&qk_hold_ns) > QK_HOLD_NS && ns_since(&qk_shown_ns) < 100000000ull && !atomic_load(&qk_gives) && q1k_may(qs_streaming(), ql_live()) && qd_ctrls_shown();
		}
	return l;
}

//! vkBeginCommandBuffer: what was noted in it was never submitted
static void qk_cb_begin(VkCommandBuffer cb)
{
	if (!atomic_load(&qk_noted))
		return;
	pthread_mutex_lock(&qk.lock);
	struct qk_list *l = qk_find(cb);
	if (l) {
		l->cb = 0;
		atomic_fetch_sub(&qk_noted, 1);
	}
	pthread_mutex_unlock(&qk.lock);
}

//! Swapchain image idx gets a new frame.
static void qk_reserved(int idx)
{
	if (idx < 0 || idx >= QD_MAX_IMAGES)
		return;
	pthread_mutex_lock(&qk.lock);
	qk.left[idx] = false;
	pthread_mutex_unlock(&qk.lock);
}

//! qs_mon_present: whether the frame of image idx is without them
static bool qk_left_out(uint32_t idx)
{
	pthread_mutex_lock(&qk.lock);
	const bool r = idx < QD_MAX_IMAGES && qk.left[idx];
	pthread_mutex_unlock(&qk.lock);
	return r;
}

//! Before a draw of the frame's own that lies at rect of an eye, its nearest corner `near` in front of it (qbd_covers)
static void qk_other(VkCommandBuffer cb, int eye, const float rect[4], float near, VkPipeline pipe)
{
	if (qd_pipeline_walls(pipe) != Q1W_NONE)
		return; // (the walls lie under the controllers wherever they are drawn: docs/streaming.md, "Over a stream they go with its picture")
	pthread_mutex_lock(&qk.lock);
	struct qk_list *l = qk_begin(cb, now_ns());
	const bool part = l && l->part; // (vrcompositor draws it itself: it does not hide itself)
	if (l)
		l->part = false;
	if (l && !part && l->others < QK_OTHERS) {
		typeof(l->other[0]) *o = &l->other[l->others++];
		memcpy(o->rect, rect, sizeof(o->rect));
		o->near = near;
		o->eye = (uint8_t)eye;
		o->pipe = (uint64_t)pipe;
	}
	pthread_mutex_unlock(&qk.lock);
}

//! A draw that is none of theirs, into the first eye: could the layer draw it, to hide what is behind it? d: as far as qk_draw has it; vs, fs: its uniforms
static void qk_panel(VkCommandBuffer cb, const struct qk_part *d, const float vs[Q1W_UNIFORMS], const float fs[Q1W_UNIFORMS])
{
	struct qk_part p = *d;
	const float *m = vs + 48; // (the mesh's own transform: a scale, and moves. The flat panels' vertex shader has none)
	float u[Q1W_UNIFORMS];
	memcpy(u, vs, sizeof(u));
	p.colour[0] = 1, p.colour[1] = p.colour[2] = 0, p.colour[3] = fs[99];
	memset(p.fade, 0, sizeof(p.fade));
	if (d->look.bent) {
		if (m[1] || m[2] || m[4] || m[6] || m[8] || m[9] || m[12] || m[13] || m[14] || m[15] != 1 || !(vs[121] > 0.05f) || p.lo[2] != p.hi[2])
			return;
		p.colour[0] = m[5], p.colour[1] = m[7], p.colour[2] = m[10] * p.lo[2] + m[11];
		p.fade[0] = vs[121], p.fade[1] = vs[122], p.fade[2] = vs[123];
		qbd_bend(u, p.lo, p.hi);
	}
	p.how[0] = p.how[1] = p.how[2] = 0;
	p.how[3] = (float)(32 | ((uint32_t)p.how[3] & 2));
	p.kind = QK_COVER;
	p.look.hides = 1;
	struct q1_page_other o = {{0}, 0, 0};
	if (!qbd_rect(u, p.lo, p.hi, p.rect))
		return;
	qpg_depth(u, p.lo, p.hi, &o);
	p.far = o.near;
	pthread_mutex_lock(&qk.lock);
	struct qk_list *l = qk_begin(cb, now_ns());
	if (l && l->panels < QK_PANELS)
		l->panel[l->panels++] = p;
	pthread_mutex_unlock(&qk.lock);
}

//! Before a draw that is none of theirs, in a frame without a stream: qk_other for it (over one, qbd_covers has worked its place out already)
static void qk_note(VkCommandBuffer cb)
{
	if (!qs_scene_w || atomic_load(&qk_is_off))
		return;
	pthread_mutex_lock(&qs_cbst_lock);
	const typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	const bool run = e && e->in_run && e->redirect && !e->compose && e->have_u && e->vb_off == 0 && e->eye >= 0 && e->eye <= 1 && e->idx >= 0;
	const typeof(qs_cbst[0]) s = run ? *e : (typeof(qs_cbst[0])){0};
	pthread_mutex_unlock(&qs_cbst_lock);
	uint32_t stride;
	bool curved;
	if (!run || !qd_pipeline_mesh((VkPipeline)s.pipe, &stride, &curved) || qbd_is_backdrop(qd_pipeline_name((VkPipeline)s.pipe)))
		return;
	float lo[3], hi[3], rect[4];
	pthread_mutex_lock(&qbm_lock);
	const struct qbm *m = qbm_find(s.vb);
	const bool known = m && m->known;
	if (known) {
		memcpy(lo, m->lo[stride == 32], sizeof(lo));
		memcpy(hi, m->hi[stride == 32], sizeof(hi));
	}
	pthread_mutex_unlock(&qbm_lock);
	if (known && curved)
		qbd_bend(s.u, lo, hi);
	if (!known || !qbd_rect(s.u, lo, hi, rect))
		return;
	struct q1_page_other o = {{0}, 0, 0};
	qpg_depth(s.u, lo, hi, &o);
	const float near = 0.004f;
	qk_other(cb, s.eye, (float[4]){rect[0] - near, rect[1] - near, rect[2] + near, rect[3] + near}, o.near, (VkPipeline)s.pipe);
}

//! A laser that would go through an eye (q1k_in_face): not drawn, by vrcompositor (of: "a frame") or by the layer ("the layer"); `ray`: in the view of the eyes' middle.
//! Said once a second, with what is known then: that is how the cause of #303 was found
static void qk_face(const char *of, const float ray[12])
{
	static _Atomic uint64_t said;
	static _Atomic unsigned times;
	const unsigned n = atomic_fetch_add(&times, 1) + 1;
	if (ns_since(&said) < 1000000000ull)
		return;
	atomic_store(&said, now_ns());
	pthread_mutex_lock(&qk.lock);
	const unsigned agree = qk.way.n, parts = qk.now.n;
	const char *why = qk.why;
	pthread_mutex_unlock(&qk.lock);
	LOG("the controllers: a laser through the face left out of %s (%u so far): from %.2f %.2f %.2f to %.2f %.2f %.2f, %.1f mm wide; %u frames since the room moved, %u parts, last: %s\n", of, n, ray[3], ray[7], ray[11],
	    ray[3] - ray[2], ray[7] - ray[6], ray[11] - ray[10], sqrtf(ray[0] * ray[0] + ray[4] * ray[4] + ray[8] * ray[8]) * 1e3f, agree, parts, why ? why : "as known");
}

//! Before an indexed draw: true when it is one of a controller's parts and the layer draws it, or a laser that nobody is to draw.
static bool qk_draw(VkCommandBuffer cb, uint32_t n, uint32_t instances, uint32_t first, int32_t base, uint32_t first_instance)
{
	if (!qs_scene_w || atomic_load(&qk_is_off))
		return false;
	pthread_mutex_lock(&qs_cbst_lock);
	const typeof(qs_cbst[0]) *e = qs_cbst_get(cb, false);
	const bool ours = e && e->in_run && e->redirect && !e->own && e->eye >= 0 && e->eye <= 1 && e->idx >= 0 && e->idx < QD_MAX_IMAGES;
	struct qk_part d = {.n = n, .first = first, .base = base};
	uint64_t pipe = 0, set = 0;
	int eye = 0, idx = 0;
	if (ours) {
		eye = e->eye, idx = e->idx;
		pipe = e->pipe, set = e->set0;
		d.vb = e->vb, d.vb_off = e->vb_off;
		d.ib = e->ib, d.ib_off = e->ib_off;
		d.index_type = (uint32_t)e->ib_type;
	}
	pthread_mutex_unlock(&qs_cbst_lock);
	if (!ours || !d.vb || !d.ib || instances != 1 || first_instance || !qd_ctrls_look((VkPipeline)pipe, &d.look))
		return false;
	float vs[Q1W_UNIFORMS], fs[Q1W_UNIFORMS];
	if (!qw_uniforms(cb, vs, fs))
		return false;
	const uint32_t *flag = (const uint32_t *)(const void *)fs;
	for (int i = 0; i < 4; i++) // (affine, both)
		if (fabsf(vs[12 + i] - (i == 3)) > 1e-4f || fabsf(vs[28 + i] - (i == 3)) > 1e-4f)
			return false;
	memcpy(d.model, vs, sizeof(d.model));
	memcpy(d.colour, fs + 96, sizeof(d.colour));
	memcpy(d.uv, fs + 104, sizeof(d.uv));
	d.how[0] = fs[120], d.how[1] = fs[132], d.how[2] = fs[134];
	d.how[3] = (float)((flag[127] ? 1 : 0) | (flag[128] ? 2 : 0) | (flag[129] ? 4 : 0) | (flag[130] ? 8 : 0) | (d.look.fades ? 16 : 0));
	if (d.look.fades) { // (it reads neither)
		d.how[0] = d.how[2] = 0;
		memcpy(d.fade, fs + 121, 3 * sizeof(float));
	}
	d.view = qpg_view_of(set);
	pthread_mutex_lock(&qbm_lock);
	const struct qbm *m = d.vb_off == 0 ? qbm_find(d.vb) : NULL;
	const bool boxed = m && m->known;
	if (boxed) {
		memcpy(d.lo, m->lo[d.look.stride == 32], sizeof(d.lo));
		memcpy(d.hi, m->hi[d.look.stride == 32], sizeof(d.hi));
	}
	pthread_mutex_unlock(&qbm_lock);
	// the eye's camera, whatever is drawn; and is it at a hand's pose?
	bool model = false;
	pthread_mutex_lock(&qk.lock);
	struct qk_list *l = qk_begin(cb, now_ns());
	if (l && !(l->cams & (1u << eye))) {
		l->cams |= (uint8_t)(1u << eye);
		memcpy(l->view[eye], vs + 16, sizeof(l->view[eye]));
		memcpy(l->proj[eye], vs + 32, sizeof(l->proj[eye]));
	}
	if (l)
		l->part = false;
	if (l && qk.way.known && !d.look.fades && !d.look.bent) {
		float at[12];
		q1k_mul(qk.way.way, d.model, at);
		for (int k = 0; k < 2; k++)
			model |= (l->hands >> k & 1) && q1k_near(at, l->at[k], Q1K_MODEL_DEG, Q1K_MODEL_M);
	}
	pthread_mutex_unlock(&qk.lock);
	const bool ray = d.look.fades && boxed && q1k_is_beam(d.lo, d.hi), quad = !model && !ray && !d.look.fades && !d.look.bent && n == 6;
	if (boxed && d.view && vs[125] == 0 && !model && !ray && !d.look.fades && eye == 0)
		qk_panel(cb, &d, vs, fs);
	if (!boxed || !d.view || vs[125] != 0 || !(model || ray || quad)) // (125: its texture coordinates are turned)
		return false;
	if (ray) {
		static const float eyes[2][2][3] = {{{0, 0, 0}, {0.064f, 0, 0}}, {{-0.064f, 0, 0}, {0, 0, 0}}};
		float at[12];
		q1k_mul(vs + 16, d.model, at);
		if (q1k_in_face(at, eyes[eye])) {
			qk_face("a frame of SteamVR's", at);
			return true;
		}
	}
	if (quad) {
		float wide = 0; // its longest side
		for (int c = 0; c < 3; c++)
			wide = fmaxf(wide, (d.hi[c] - d.lo[c]) * sqrtf(d.model[c] * d.model[c] + d.model[4 + c] * d.model[4 + c] + d.model[8 + c] * d.model[8 + c]));
		if (wide > Q1K_DOT_M)
			return false;
	}
	d.kind = quad ? QK_DOT : ray ? QK_BEAM : QK_MODEL;
	if (model)
		d.how[1] = -3.2f; // (its texture at the detail the picture shows: ctrls.frag)
	const bool seen = qbd_rect(vs, d.lo, d.hi, d.rect);
	struct q1_page_other o = {{0}, 0, 0};
	qpg_depth(vs, d.lo, d.hi, &o);
	d.far = 2 * o.mid - o.near;
	bool take = false;
	pthread_mutex_lock(&qk.lock);
	l = qk_find(cb);
	if (l) {
		bool dot = !quad;
		for (int k = 0; k < 4 && !dot; k++)
			dot = qk.dot[k] == d.view;
		if (!dot) {
			if (l->quads < QK_QUADS && eye == 0)
				l->q[l->quads++] = d;
			pthread_mutex_unlock(&qk.lock);
			return false;
		}
		uint32_t i = 0; // (the other eye drew it already?)
		while (i < l->n && !(l->p[i].vb == d.vb && l->p[i].ib == d.ib && l->p[i].n == n && l->p[i].first == first && l->p[i].base == base && !(l->p[i].eyes & (1u << eye)) &&
		                     memcmp(l->p[i].model, d.model, sizeof(d.model)) == 0))
			i++;
		if (i < QK_PARTS) {
			if (i == l->n) {
				l->p[l->n++] = d;
				if (!seen) // (no matter for what is in front of it)
					memset(l->p[i].rect, 0, sizeof(l->p[i].rect));
			}
			l->p[i].eyes |= (uint8_t)(1u << eye);
			take = l->take;
			l->part = !take;
			qk.left[idx] |= take;
			qk.taken += take;
		}
	}
	pthread_mutex_unlock(&qk.lock);
	return take;
}

//! What else of the frame may lie in front of one of its parts, where the first eye saw them: into its covers. 0: all of that can be drawn; else what cannot,
//! its pipeline
static uint64_t qk_covered(struct qk_list *l)
{
	bool taken[QK_PANELS] = {false};
	uint64_t by = 0;
	for (uint32_t i = 0; i < l->n; i++) {
		const struct qk_part *p = &l->p[i];
		const int eye = p->eyes & 1 ? 0 : 1;
		if (p->kind != QK_MODEL)
			continue;
		for (uint32_t k = 0; k < l->others; k++) {
			const float *a = p->rect, *b = l->other[k].rect, near = QK_COVER_NEAR;
			if (l->other[k].eye != eye || l->other[k].near >= p->far + near || a[0] - near >= b[2] || b[0] >= a[2] + near || a[1] - near >= b[3] || b[1] >= a[3] + near)
				continue;
			const bool now = l->other[k].near < p->far && a[0] < b[2] && b[0] < a[2] && a[1] < b[3] && b[1] < a[3];
			uint32_t c = 0; // (the same draw: qk_other's place has 0.004 more on each side)
			while (c < l->panels && !(eye == 0 && fabsf(l->panel[c].far - l->other[k].near) < 1e-3f && fabsf(l->panel[c].rect[0] - b[0]) < 0.006f &&
			                          fabsf(l->panel[c].rect[1] - b[1]) < 0.006f && fabsf(l->panel[c].rect[2] - b[2]) < 0.006f && fabsf(l->panel[c].rect[3] - b[3]) < 0.006f))
				c++;
			if (c < l->panels && taken[c])
				continue;
			if (c == l->panels || l->covers == QK_COVERS || atomic_load(&qk_no_covers)) {
				by = now ? l->other[k].pipe : by;
				continue;
			}
			taken[c] = true;
			l->c[l->covers++] = l->panel[c];
		}
	}
	return by;
}

//! Call with qk.lock held: what a frame says of the way from SteamVR's room to the driver's space; `head`: its head's pose. NULL: known; else why not.
static const char *qk_way_locked(const struct qk_list *l, struct q1_frame_pose *head_)
{
	const struct q1_ctrl_poses *t_ = qk_poses();
	struct q1_frame_pose head;
	if (!t_ || !q1_frame_get(t_, __atomic_load_n(&t_->newest, __ATOMIC_ACQUIRE), &head))
		return "no poses from the driver";
	*head_ = head;
	if (l->cams != 3)
		return "only one eye has something";
	float h[12], middle[12], eye[2][3];
	q1_ctrl_mat(head.q, head.pos, h);
	if (!q1k_eyes(l->view, middle, eye))
		return "the eyes do not look the same way";
	q1k_way_look(&qk.way, h, middle);
	if (!qk.way.known)
		return "the way from SteamVR's room is not known yet";
	memcpy(qk.eye, eye, sizeof(qk.eye));
	return NULL;
}

//! Call with qk.lock held, the way known: each part of the list from SteamVR's room to the hand it hangs on. NULL: done; else why not.
static const char *qk_seat_locked(struct qk_list *l, const struct q1_frame_pose *head, uint64_t t)
{
	const struct q1_ctrl_poses *t_ = qk_poses();
	struct q1_ctrl_pose pose[2];
	float inv[2][12], at[2][12];
	bool have[2];
	for (int k = 0; k < 2; k++) {
		have[k] = q1_ctrl_get(t_, k, 0, &pose[k]) && pose[k].valid;
		if (have[k]) {
			q1_ctrl_at(&pose[k], head->at_ns, at[k]);
			have[k] = q1k_inv(at[k], inv[k]);
		}
	}
	int body[2] = {-1, -1};
	float end[QK_PARTS][3]; // (of the lasers, as this frame had them)
	for (uint32_t i = 0; i < l->n; i++) {
		struct qk_part *p = &l->p[i];
		float d[12], best = 0.3f; // (further from its hand than this, it is not in it)
		q1k_mul(qk.way.way, p->model, d);
		for (int r = 0; r < 3; r++)
			end[i][r] = d[4 * r + 3] - d[4 * r + 2];
		int hand = -1;
		for (int k = 0; k < 2; k++) {
			const float x = d[3] - at[k][3], y = d[7] - at[k][7], z = d[11] - at[k][11], far = have[k] ? sqrtf(x * x + y * y + z * z) : INFINITY;
			if (far < best)
				best = far, hand = k;
		}
		if (p->kind == QK_DOT) { // (its hand is the one whose laser ends there: below)
			memcpy(p->model, d, sizeof(d));
			continue;
		}
		if (p->kind == QK_BEAM) {
			float in[2][12] = {{0}};
			for (int k = 0; k < 2; k++)
				if (have[k])
					q1k_mul(inv[k], d, in[k]);
			hand = q1k_beam_hand(qk.ray, have, in, pose, t);
			if (hand < 0)
				return "a laser in no hand";
		}
		if (hand < 0)
			return "a model in no hand";
		p->hand = (uint8_t)hand;
		q1k_mul(inv[hand], d, p->model);
		// (a model, never the laser: as the room is recentred SteamVR leaves the models out of two or three frames, and the laser alone, put where the model
		// sits, was a cylinder of a metre around the head: the whole view blue, worn 2026-12-30, #303)
		if (p->kind == QK_MODEL && (body[hand] < 0 || l->p[body[hand]].n < p->n))
			body[hand] = (int)i;
	}
	for (int k = 0; k < 2; k++) {
		if (body[k] < 0)
			continue;
		float was[12], fix[12];
		memcpy(was, l->p[body[k]].model, sizeof(was));
		q1k_seat_look(&qk.seat[k], was, &pose[k], t);
		if (!q1k_seat_sure(&qk.seat[k]))
			return "a hand that moves too fast to say where its model sits";
		// all of the hand's parts are off by the same, what the prediction differed by
		if (!q1k_inv(was, fix))
			return "a model without a size";
		q1k_mul(qk.seat[k].in, fix, fix);
		for (uint32_t i = 0; i < l->n; i++)
			if (l->p[i].hand == k && l->p[i].kind != QK_DOT)
				q1k_mul(fix, l->p[i].model, l->p[i].model);
	}
	// a laser's end, and the dot there
	for (uint32_t i = 0; i < l->n; i++) {
		struct qk_part *p = &l->p[i];
		if (p->kind != QK_BEAM)
			continue;
		for (uint32_t k = 0; k < l->n; k++)
			if (l->p[k].kind == QK_DOT && q1k_off(l->p[k].model, end[i]) < Q1K_DOT_OFF_M)
				l->p[k].hand = (uint8_t)(p->hand | 2);
		for (uint32_t k = 0; k < l->quads; k++) {
			float d[12];
			q1k_mul(qk.way.way, l->q[k].model, d);
			if (q1k_off(d, end[i]) < Q1K_DOT_OFF_M) {
				qk.dot[qk.next_dot++ % 4] = l->q[k].view; // (from the next frame on)
				LOG("the controllers: a laser's dot found: a quad %.0f mm from where it ends\n", q1k_off(d, end[i]) * 1e3f);
			}
		}
	}
	for (uint32_t k = 0; k < l->n; k++)
		if (l->p[k].kind == QK_DOT) {
			if (!(l->p[k].hand & 2)) { // (something else has its texture: vrcompositor's again)
				for (int i = 0; i < 4; i++)
					qk.dot[i] = qk.dot[i] == l->p[k].view ? 0 : qk.dot[i];
				return "a dot without a laser";
			}
			l->p[k].hand &= 1;
		}
	return NULL;
}

//! vkQueueSubmit of a frame (qmc_submit): what was noted in cb is the thread's from here on
static void qk_submit(struct device *d, VkCommandBuffer cb)
{
	if (!atomic_load(&qk_noted))
		return;
	const uint64_t t = now_ns();
	static struct qk_list l; // (the render thread's)
	pthread_mutex_lock(&qk.lock);
	struct qk_list *of = qk_find(cb);
	if (!of) {
		pthread_mutex_unlock(&qk.lock);
		return;
	}
	l = *of;
	of->cb = 0;
	atomic_fetch_sub(&qk_noted, 1);
	struct q1_frame_pose head;
	const char *why = qk_way_locked(&l, &head);
	why = why || !l.n ? why : qk_seat_locked(&l, &head, t);
	const uint64_t covered = l.n ? qk_covered(&l) : 0;
	for (uint32_t i = 0; i < l.covers && !why; i++) {
		float m[12];
		memcpy(m, l.c[i].model, sizeof(m));
		q1k_mul(qk.way.way, m, l.c[i].model);
	}
	qk.covered = covered ? qk.covered + 1 : 0;
	if (qk.covered >= QK_COVERED) {
		if (!qk.held_ns)
			qk.held_ns = t, qk.held_by = covered;
		atomic_store(&qk_hold_ns, t);
	}
	const uint64_t was = qk.held_ns && t - atomic_load(&qk_hold_ns) > QK_HOLD_NS ? t - qk.held_ns : 0, by = qk.held_by;
	if (was)
		qk.held_ns = 0;
	qk.held += covered != 0;
	qk.hidden += l.covers > 0;
	qk.ready = l.n > 0 && !why;
	qk.frames += l.n > 0;
	qk.lost += why && l.take;
	qk.why = why ? why : covered ? "something in front of one" : NULL;
	if (!why) { // (when they were left out and are not as known: the last ones, for this frame)
		static uint64_t bits[4]; // (the thread may be at the list before this one, or the one before that)
		static unsigned at;
		uint64_t b = 0;
		for (uint32_t i = 0; i < l.n; i++)
			b |= qk_bit(l.p[i].vb) | qk_bit(l.p[i].ib) | qk_bit(l.p[i].view);
		for (uint32_t i = 0; i < l.covers; i++)
			b |= qk_bit(l.c[i].vb) | qk_bit(l.c[i].ib) | qk_bit(l.c[i].view);
		bits[at++ % 4] = b;
		atomic_store(&qk_reads, bits[0] | bits[1] | bits[2] | bits[3]);
		qk.now = l;
	}
	pthread_mutex_unlock(&qk.lock);
	static uint64_t said;
	if (was && t - said > 1000000000ull) {
		said = t;
		const char *name = qd_pipeline_name((VkPipeline)by);
		LOG("the controllers: vrcompositor drew them for %.1f s: something in front that the layer cannot draw (%s)\n", (double)was / 1e9, name ? name : "not one of SteamVR's");
	}
	if (l.n) {
		atomic_store(&qk_wanted_ns, t);
		qk_wanted(d);
	}
}

//! Logged with the others' statistics, every 5 s
static void qk_stats(void)
{
	pthread_mutex_lock(&qk.lock);
	const unsigned f = qk.frames, taken = qk.taken, held = qk.held, lost = qk.lost, hidden = qk.hidden;
	const char *why = qk.why;
	const uint32_t n = qk.now.n;
	const struct q1k_seat a = qk.seat[0], b = qk.seat[1];
	qk.frames = qk.taken = qk.held = qk.lost = qk.hidden = 0;
	pthread_mutex_unlock(&qk.lock);
	if (f)
		LOG("the controllers in 5 s: %u frames of vrcompositor's with them (%u parts), %u draws left out, %u frames with a panel that may hide some, %u with something else in front, %u left out and not as known; "
		    "last: %s; seats: left %.1f %.1f %.1f mm (to %.1f deg, %.1f mm), right %.1f %.1f %.1f mm (to %.1f deg, %.1f mm)\n",
		    f, n, taken, hidden, held, lost, why ? why : "as known", a.in[3] * 1e3f, a.in[7] * 1e3f, a.in[11] * 1e3f, a.deg, a.m * 1e3f, b.in[3] * 1e3f, b.in[7] * 1e3f, b.in[11] * 1e3f, b.deg,
		    b.m * 1e3f);
}
