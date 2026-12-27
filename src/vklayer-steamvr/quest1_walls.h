// quest1_walls.h: the play area's bounds ("walls") of SteamVR drawn with an app's or a stream's picture (quest1_walls.c, quest1_walls_draw.c): which
// draws they are, what each needs, where it lies in the picture, and when it is sure enough to take them out of vrcompositor's own pass.
// No Vulkan in here: test_walls.c checks it on the PC (tests/test_native.py).
//
// Matrices are 4x4, row-major, for column vectors (clip = projection * view * model * position), as quest1_backdrop.h has them. Those of the
// distortion pass' uniforms are the other way round (quest1_compose.c, qmc_mul).
#pragma once

#include "quest1_appcopy.h"
#include "quest1_backdrop.h"

//! What SteamVR 2.19.3 draws them with, by its two shaders' code (size, FNV-1a). Another version's are not known: SteamVR draws them itself.
enum q1w_kind
{
	Q1W_NONE,
	Q1W_LINES,   //!< distort_geom_hard_bounds_aa_lines_ps
	Q1W_SQUARES, //!< distort_geom_hard_bounds_aa_squares_ps
};
#define Q1W_VS_SIZE 2900 // (both have the same vertex shader)
#define Q1W_VS_FNV 0x2df3915781a4dde3ull
#define Q1W_LINES_SIZE 3760
#define Q1W_LINES_FNV 0x0aeaf7891671867full
#define Q1W_SQUARES_SIZE 4264
#define Q1W_SQUARES_FNV 0x248c51c45f8b1526ull

#define Q1W_UNIFORMS 136 // floats of the draw's uniforms that are read: up to the ends and the turn of its texture coordinates

//! What a mesh needs of the uniforms
struct q1w_mesh
{
	float model[12];  //!< to the room
	float colour[4];
	float uv[6];      //!< u' = uv[0] u + uv[1] v + uv[4], v' = uv[2] u + uv[3] v + uv[5]
};

//! From the uniforms that the vertex shader reads (`vs`) and the fragment shader (`fs`: the same buffer in 2.19.3). False: not as known.
static inline bool q1w_mesh_from(struct q1w_mesh *m, const float vs[Q1W_UNIFORMS], const float fs[Q1W_UNIFORMS])
{
	for (int i = 0; i < 4; i++)
		if (!(fabsf(vs[12 + i] - (i == 3)) < 1e-4f) || !isfinite(fs[96 + i]))
			return false;
	memcpy(m->model, vs, sizeof(m->model));
	memcpy(m->colour, fs + 96, sizeof(m->colour));
	const float *a = vs + 104, *b = vs + 106, turn = vs[125]; // the texture coordinates' two ends, or their turn around the middle
	if (turn != 0) {
		const float c = cosf(turn), s = sinf(turn);
		const float t[6] = {c, -s, s, c, 0.5f - 0.5f * c + 0.5f * s, 0.5f - 0.5f * s - 0.5f * c};
		memcpy(m->uv, t, sizeof(t));
	} else {
		const float t[6] = {b[0] - a[0], 0, 0, b[1] - a[1], a[0], a[1]};
		memcpy(m->uv, t, sizeof(t));
	}
	for (int i = 0; i < 12; i++)
		if (!isfinite(m->model[i]) || (i < 6 && !isfinite(m->uv[i])))
			return false;
	return true;
}

//! One draw, kept from vrcompositor's recording to the submit (handles as integers)
struct q1w_draw
{
	struct q1w_mesh m;
	uint64_t vb, ib, vb_off, ib_off;
	uint32_t index_type, n, first;
	int32_t base;
	uint8_t kind;
	bool boxed;        //!< lo..hi is the box of its vertices
	float lo[3], hi[3];
};

#define Q1W_DRAWS 96 // an eye (2.19.3: 45 or 46)
struct q1w_list
{
	uint64_t cb;       //!< the command buffer they were recorded in, 0: free
	uint64_t ns;
	bool take;         //!< they are not in it: they go with the picture
	bool link;         //!< a frame of Steam Link VR's: the picture may be one that was shown before
	bool stale;        //!< one of their buffers was written again after it was drawn from
	bool cam[2];
	struct qbd_cam eye[2]; //!< the eye's camera, when `cam`
	float px[2];       //!< pixels over one unit of x / z, in vrcompositor's render
	uint32_t n[2];
	struct q1w_draw d[2][Q1W_DRAWS];
};

//! Buffer b is written in the list's command buffer: whether something noted reads it
static inline bool q1w_reads(const struct q1w_list *l, uint64_t b)
{
	for (int e = 0; e < 2; e++)
		for (uint32_t i = 0; i < l->n[e]; i++)
			if (l->d[e][i].vb == b || l->d[e][i].ib == b)
				return true;
	return false;
}

// --- from the walls' room to the pictures' ------------------------------------------------------------------------------
//
// The walls are placed in the space of their own view matrix, the picture in that of the distortion pass' poses. The eye of a frame is in both, so
// its view and its pose give the way from one to the other: nothing, or a fixed step, whatever the head does. But vrcompositor may write that
// pose later than it drew (the memory is read at the submit): with the head turning, the two are then not of the same moment, and the way
// is off by what the head moved in between.
//
// So how far off it can be is known: the head's own motion from frame to frame, some of them. One frame proves nothing (another room begins, a
// pose is not written yet); Q1W_LEARN in a row do whose ways are one, as near as each can tell. The way is then that of the frame in which
// the head moved least. (Until 2026-12-24 evening frames had to agree to 0.1 degree and 2 mm, moving or not: never known with a head that does not
// rest, or known wrong while it turned evenly.)

#define Q1W_LEARN 8            //!< frames in a row that agree, before the first one without vrcompositor's walls
#define Q1W_SAME_DEG 0.1f      //!< they agree: this much apart at most, seen from the eye, the head at rest
#define Q1W_SAME_M 0.002f
#define Q1W_BEHIND 2           //!< frames that the pose may be off by
#define Q1W_FAST_DEG 3.0f      //!< moved more than this since the last frame: it says nothing
#define Q1W_FAST_M 0.05f
#define Q1W_SURE_DEG 1.5f      //!< the best of them must be known to this
#define Q1W_SURE_M 0.03f
#define Q1W_NOTHING_DEG 0.5f   //!< so near to nothing, it is nothing
#define Q1W_NOTHING_M 0.01f
#define Q1W_LATE_NS 500000000ull //!< so long off the way that is known: another one
#define Q1W_OFF_DEG 10.0f      //!< at once when it is this far off, more than any head moved
#define Q1W_OFF_M 0.3f
#define Q1W_FORGET_NS 10000000000ull //!< a failure counts no more after so long without one

struct q1w_room
{
	bool known;
	float way[16];   //!< the walls' room to the pictures', when known
	float best[16], deg, m; //!< the way of the frame that knew it best, of those that agree, and how far off it can be
	float was_deg, was_m;   //!< how far the head went in the frame before
	unsigned steady; //!< frames in a row that agree with it
	uint64_t late_ns; //!< since when frames are off `way`, 0: they are not
	unsigned bad;
	uint64_t bad_ns, hold_ns;
};

//! `view`: the walls' (their room to the eye); `pose`: the distortion pass' (row vectors: the eye to the pictures' room)
static inline void q1w_way(float out[16], const float pose[16], const float view[16])
{
	for (int r = 0; r < 4; r++)
		for (int c = 0; c < 4; c++) {
			out[4 * r + c] = 0;
			for (int k = 0; k < 4; k++)
				out[4 * r + c] += pose[4 * k + r] * view[4 * k + c];
		}
}

//! How far apart two ways are: the angle, and the distance at the point `at`
static inline void q1w_apart(const float a[16], const float b[16], const float at[3], float *deg, float *m)
{
	float turn = 0, d = 0;
	for (int r = 0; r < 3; r++) {
		float s = a[4 * r + 3] - b[4 * r + 3];
		for (int c = 0; c < 3; c++) {
			const float x = a[4 * r + c] - b[4 * r + c];
			turn += x * x;
			s += x * at[c];
		}
		d += s * s;
	}
	const float chord = sqrtf(turn / 8); // (|A - B| = 2 sqrt 2 sin(angle / 2))
	*deg = 2 * asinf(chord < 1 ? chord : 1) * 57.29578f;
	*m = sqrtf(d);
}

static inline bool q1w_within(const float a[16], const float b[16], const float at[3], float max_deg, float max_m)
{
	float deg, m;
	q1w_apart(a, b, at, &deg, &m);
	return deg <= max_deg && m <= max_m; // (not a number: false)
}

//! A frame with walls whose picture carries them, or would: its `way`, seen from the eye at `at`, which moved by so much since the frame before
static inline void q1w_look(struct q1w_room *s, const float way[16], const float at[3], float moved_deg, float moved_m, uint64_t now)
{
	static const float nothing[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
	float deg, m;
	q1w_apart(way, nothing, at, &deg, &m);
	if (!(deg <= 180) || !(m < 1e6f)) { // (not a number)
		s->steady = 0;
		return;
	}
	const float most_deg = fmaxf(moved_deg, s->was_deg), most_m = fmaxf(moved_m, s->was_m); // (it may just have stopped)
	s->was_deg = isfinite(moved_deg) ? moved_deg : 0;
	s->was_m = isfinite(moved_m) ? moved_m : 0;
	if (!(most_deg <= Q1W_FAST_DEG) || !(most_m <= Q1W_FAST_M))
		return;
	const float off_deg = Q1W_SAME_DEG + Q1W_BEHIND * most_deg, off_m = Q1W_SAME_M + Q1W_BEHIND * most_m;
	const bool agrees = s->steady && q1w_within(way, s->best, at, off_deg + s->deg, off_m + s->m);
	s->steady = agrees ? s->steady + 1 : 1;
	if (!agrees || off_deg / Q1W_SURE_DEG + off_m / Q1W_SURE_M < s->deg / Q1W_SURE_DEG + s->m / Q1W_SURE_M) {
		memcpy(s->best, way, sizeof(s->best));
		s->deg = off_deg;
		s->m = off_m;
	}
	if (s->steady >= Q1W_LEARN && s->deg <= Q1W_SURE_DEG && s->m <= Q1W_SURE_M) {
		const bool none = q1w_within(s->best, nothing, at, Q1W_NOTHING_DEG + s->deg, Q1W_NOTHING_M + s->m);
		memcpy(s->way, none ? nothing : s->best, sizeof(s->way));
		s->known = true;
		s->late_ns = 0;
		return;
	}
	if (!s->known)
		return;
	if (q1w_within(way, s->way, at, Q1W_NOTHING_DEG + Q1W_SURE_DEG + off_deg, Q1W_NOTHING_M + Q1W_SURE_M + off_m)) {
		s->late_ns = 0;
		return;
	}
	if (!s->late_ns)
		s->late_ns = now;
	if (now - s->late_ns > Q1W_LATE_NS || !q1w_within(way, s->way, at, Q1W_OFF_DEG, Q1W_OFF_M))
		s->known = false; // (moved, or never what it was taken for: vrcompositor draws them until frames agree again)
}

//! A frame with walls that could not carry them
static inline void q1w_unfit(struct q1w_room *s) { s->steady = 0; }

//! Whether the next frame's walls go with the picture
static inline bool q1w_ready(const struct q1w_room *s, uint64_t now) { return s->known && now >= s->hold_ns; }

//! They were taken out of a frame, and its picture did not come: vrcompositor draws them for a second, then two, four, eight.
static inline void q1w_failed(struct q1w_room *s, uint64_t now)
{
	if (now - s->bad_ns > Q1W_FORGET_NS + (1000000000ull << s->bad))
		s->bad = 0;
	s->hold_ns = now + (1000000000ull << s->bad);
	s->bad_ns = now;
	s->bad += s->bad < 3;
	s->steady = 0;
}

// --- a stream's pictures, shown for several frames ------------------------------------------------------------------------
//
// An app's picture is copied in each frame, a stream's when a new one came, often in every second frame only. What a picture has over it, it
// keeps: a frame that shows it again has its walls already. Whether the frame gets a new one is not known yet when vrcompositor draws them.
// So they are left out of its eyes only when the picture shown last has them, whichever it will be then: a new one gets them too. The first
// one gets them in a frame that has vrcompositor's as well, when they are at their faintest.

#define Q1W_SLOW_NS 500000000ull //!< vrcompositor's frames may take that long (q1w_known)
#define Q1W_OLD_NS 100000000ull //!< a picture older than this: the stream waits, the head does not. vrcompositor draws them where they are now

//! Whether a picture that got its walls at `since` (0: it has none) still stands for them
static inline bool q1w_carried(uint64_t since, uint64_t now) { return since && now >= since && now - since < Q1W_OLD_NS; }

//! Where a game's picture lies in the world, and since when. A game that loads gives the same one again and again: the walls in it lie where the eye
//! was as the game drew it, and only turn with the head. Worn, 2026-12-27, Pistol Whip loading: "the walls are fixed to my head's view, they come and go
//! rightly as my hand gets near". So they are the picture's only while it follows the head; a head that is still at all is one on a table.
struct q1w_age
{
	float clip[12]; //!< struct q1d_stream_half's
	uint64_t ns;    //!< 0: none yet
};

static inline void q1w_aged(struct q1w_age *a, const float clip[12], uint64_t now)
{
	bool other = !a->ns;
	for (int i = 0; i < 12 && !other; i++)
		other = !(fabsf(a->clip[i] - clip[i]) <= 1e-4f); // (it is worked out again in each frame: not the same to the bit)
	if (!other)
		return;
	memcpy(a->clip, clip, sizeof(a->clip));
	a->ns = now;
}

//! Whether the walls of vrcompositor's frame at `since` still are those of a stream's pictures that come by themselves (quest1_live.c). They
//! are given up a moment after a frame without any (`none`), but not because the next frame is late: with the GPU full its frames came
//! more than 100 ms apart, the pictures then lost their walls, vrcompositor drew them for seconds, in its eyes, which cost more, and its
//! frames came later still (worn and on the bench, 2026-12-25).
static inline bool q1w_known(uint64_t since, bool none, uint64_t now)
{
	return since && now >= since && now - since < (none ? Q1W_OLD_NS : Q1W_SLOW_NS);
}

// --- where they lie in the picture ----------------------------------------------------------------------------------------

//! A half's picture, as the distortion pass places it: its eye's projection and view (row vectors), the part of the texture it is in
struct q1w_pic
{
	bool have;
	float proj[16], view[16], pose[16]; //!< pose: the frame's own eye's
	float uv[4];
};

struct q1w_view
{
	float eye[3];  //!< the picture's eye, in the walls' room
	float at[9];   //!< a direction from there to the picture's x, y, w (as Vulkan has them, row 0 at y = -w)
	float px;      //!< the picture's pixels to one of vrcompositor's render: the lines are as wide as they were there
};

//! A part of the buffer that shows something of a half's picture: `of` (u0, v0, u1, v1, as q1w_pic's uv has them) in w x h pixels at x, y
struct q1w_part
{
	uint8_t half;
	float of[4];
	uint32_t x, y, w, h;
	struct q1w_view v;
};

//! An app's two eyes, one over the other, with Q1_APP_EDGE rows more on both sides
static inline uint32_t q1w_app_parts(struct q1w_part p[2], const uint32_t eye[2])
{
	const float edge = (float)Q1_APP_EDGE / (float)eye[1];
	for (int k = 0; k < 2; k++) {
		const struct q1w_part t = {(uint8_t)k, {0, -edge, 1, 1 + edge}, 0, q1_app_row(k, eye[1]) - Q1_APP_EDGE, eye[0], eye[1] + 2 * Q1_APP_EDGE};
		p[k] = t;
	}
	return 2;
}

//! One rectangle of a stream's buffer of w x h (0..1) that shows the part `of` of its half's picture. False: not one.
static inline bool q1w_part_at(struct q1w_part *p, int half, const float of[4], const float at[4], uint32_t w, uint32_t h)
{
	memset(p, 0, sizeof(*p));
	p->half = (uint8_t)half;
	memcpy(p->of, of, sizeof(p->of));
	const float x0 = at[0] * (float)w, y0 = at[1] * (float)h, x1 = at[2] * (float)w, y1 = at[3] * (float)h;
	if (!(x0 > -0.5f && y0 > -0.5f && x1 < (float)w + 0.5f && y1 < (float)h + 0.5f && x1 - x0 >= 1 && y1 - y0 >= 1))
		return false;
	p->x = (uint32_t)(x0 + 0.5f), p->y = (uint32_t)(y0 + 0.5f);
	p->w = (uint32_t)(x1 + 0.5f) - p->x, p->h = (uint32_t)(y1 + 0.5f) - p->y;
	return true;
}

//! Steam Link VR's picture of one half: its wide view (`uv`), and the sharp inset (`tile`) that Monado puts over the part `place` of it
//! (place[2] <= place[0]: none). The number of parts, 0: not as known.
static inline uint32_t q1w_link_parts(struct q1w_part p[2], int half, const float uv[4], const float place[4], const float tile[4], uint32_t w, uint32_t h)
{
	const float wide[4] = {fminf(uv[0], uv[2]), fminf(uv[1], uv[3]), fmaxf(uv[0], uv[2]), fmaxf(uv[1], uv[3])};
	if (!q1w_part_at(&p[0], half, wide, wide, w, h))
		return 0;
	if (!(place[2] > place[0]))
		return 1;
	return place[3] > place[1] && q1w_part_at(&p[1], half, place, tile, w, h) ? 2 : 0;
}

//! Into t->v, for the half's picture p. `way`: q1w_way's; `px`: q1w_list's. False: the uniforms are not what they should be.
static inline bool q1w_view_from(struct q1w_part *t, const struct q1w_pic *p, const float way[16], float px)
{
	struct q1w_view *v = &t->v;
	const float *P = p->proj, *W = p->view;
	for (int i = 0; i < 16; i++)
		if (!isfinite(P[i]) || !isfinite(W[i]) || !isfinite(way[i]))
			return false;
	for (int i = 0; i < 4; i++) // an affine view, w = -z
		if (fabsf(W[4 * i + 3] - (i == 3)) > 1e-3f || fabsf(P[4 * i + 3] + (i == 2)) > 1e-3f)
			return false;
	if (fabsf(P[0]) < 0.01f || fabsf(P[5]) < 0.01f || fabsf(P[12]) > 1e-3f || fabsf(P[13]) > 1e-3f || !(px > 0))
		return false;
	float V[16], C[12]; // the walls' room to the picture's eye, and to x, y, w
	for (int r = 0; r < 4; r++)
		for (int c = 0; c < 4; c++)
			V[4 * r + c] = W[r] * way[c] + W[4 + r] * way[4 + c] + W[8 + r] * way[8 + c] + W[12 + r] * way[12 + c];
	static const int row[3] = {0, 1, 3};
	for (int r = 0; r < 3; r++)
		for (int c = 0; c < 4; c++)
			C[4 * r + c] = P[row[r]] * V[c] + P[4 + row[r]] * V[4 + c] + P[8 + row[r]] * V[8 + c] + (c == 3 ? P[12 + row[r]] : 0);
	// where the eye is: the only point with x = y = w = 0
	const float *a = C, *b = C + 4, *c = C + 8;
	const float bc[3] = {b[1] * c[2] - b[2] * c[1], b[2] * c[0] - b[0] * c[2], b[0] * c[1] - b[1] * c[0]};
	const float ca[3] = {c[1] * a[2] - c[2] * a[1], c[2] * a[0] - c[0] * a[2], c[0] * a[1] - c[1] * a[0]};
	const float ab[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
	const float det = a[0] * bc[0] + a[1] * bc[1] + a[2] * bc[2];
	if (!(fabsf(det) > 1e-6f))
		return false;
	for (int i = 0; i < 3; i++)
		v->eye[i] = -(bc[i] * a[3] + ca[i] * b[3] + ab[i] * c[3]) / det;
	// the picture's clip coordinates to its texture's (y up there, v from uv[1] to uv[3]), and those to the part's own
	const float du = p->uv[2] - p->uv[0], dv = p->uv[3] - p->uv[1], sx = 1 / (t->of[2] - t->of[0]), sy = 1 / (t->of[3] - t->of[1]);
	if (!(fabsf(du) > 0.01f) || !(fabsf(dv) > 0.01f) || !(sx > 0 && sx < 100) || !(sy > 0 && sy < 100))
		return false;
	for (int i = 0; i < 3; i++) {
		v->at[i] = sx * (du * a[i] + (p->uv[0] + p->uv[2] - t->of[0] - t->of[2]) * c[i]);
		v->at[3 + i] = sy * (-dv * b[i] + (p->uv[1] + p->uv[3] - t->of[1] - t->of[3]) * c[i]);
		v->at[6 + i] = c[i];
	}
	// (not under 0.7: a line's soft edges would be less than a pixel and a half)
	v->px = fminf(2.5f, fmaxf(0.7f, fabsf(P[0] * du) * sx * 0.5f * (float)t->w / px));
	return isfinite(v->eye[0]) && isfinite(v->eye[1]) && isfinite(v->eye[2]);
}

//! What the shaders get for a mesh (walls.vert, walls.frag)
struct q1w_push
{
	float model[12]; //!< its vertices to the room, from the picture's eye
	float at[9];     //!< q1w_view's
	float uv[6];     //!< q1w_mesh's
	float px;
	float colour[4];
};
_Static_assert(sizeof(struct q1w_push) == 128, "what every driver has room for");

static inline void q1w_push_from(struct q1w_push *p, const struct q1w_mesh *m, const struct q1w_view *v)
{
	memcpy(p->model, m->model, sizeof(p->model));
	for (int r = 0; r < 3; r++)
		p->model[4 * r + 3] -= v->eye[r];
	memcpy(p->at, v->at, sizeof(p->at));
	memcpy(p->uv, m->uv, sizeof(p->uv));
	p->px = v->px;
	memcpy(p->colour, m->colour, sizeof(p->colour));
}

//! Whether something of the box lo..hi may be in the picture
static inline bool q1w_seen(const struct q1w_push *p, const float lo[3], const float hi[3])
{
	unsigned out = 0x1f; // the sides that all corners are beyond
	for (int k = 0; k < 8 && out; k++) {
		const float c[3] = {k & 1 ? hi[0] : lo[0], k & 2 ? hi[1] : lo[1], k & 4 ? hi[2] : lo[2]};
		float d[3], s[3];
		for (int r = 0; r < 3; r++)
			d[r] = p->model[4 * r] * c[0] + p->model[4 * r + 1] * c[1] + p->model[4 * r + 2] * c[2] + p->model[4 * r + 3];
		for (int r = 0; r < 3; r++)
			s[r] = p->at[3 * r] * d[0] + p->at[3 * r + 1] * d[1] + p->at[3 * r + 2] * d[2];
		out &= (s[0] < -s[2]) | (s[0] > s[2]) << 1 | (s[1] < -s[2]) << 2 | (s[1] > s[2]) << 3 | (s[2] <= 0) << 4;
	}
	return !out;
}
