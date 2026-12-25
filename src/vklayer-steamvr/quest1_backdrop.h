// quest1_backdrop.h: the surroundings of SteamVR's home (sky, floor) drawn less often than its frames: which draws they are, when they
// are drawn again, where an older drawing of them lies in a new frame, and what part of an eye is covered by what is drawn over them
// (quest1_backdrop.c; docs/performance.md, 2026-12-24). No Vulkan in here: test_backdrop.c checks it on the PC.
//
// Matrices are those of vrcompositor's uniforms: 4x4, row-major, for column vectors (clip = projection * view * model * position).
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "../monado/src/xrt/compositor/main/quest1_direct_proto.h"

//! Whether the fragment shader in SteamVR's file `name` draws the surroundings: they come before anything else in an eye, write no
//! depth, and are the same from one frame to the next but for the aurora's slow drift (SteamVR 2.19.3).
static inline bool qbd_is_backdrop(const char *name)
{
	static const char *const prefix[] = {"distort_geom_aurora_", "distort_geom_floor_", "distort_geom_horizon_", "distort_geom_fresnel_",
	                                     "distort_panorama_"};
	for (unsigned i = 0; name && i < sizeof(prefix) / sizeof(prefix[0]); i++)
		if (strncmp(name, prefix[i], strlen(prefix[i])) == 0)
			return true;
	return false;
}

//! An eye's camera in a frame: its uniforms' view and projection
struct qbd_cam
{
	float view[16], proj[16];
};

//! From the 48 floats that begin a draw's uniforms (model, view, projection). False when they are not what they should be.
static inline bool qbd_cam_from(struct qbd_cam *c, const float u[48])
{
	const float *v = u + 16, *p = u + 32;
	for (int i = 0; i < 48; i++)
		if (!isfinite(u[i]))
			return false;
	for (int i = 0; i < 4; i++)
		if (fabsf(v[12 + i] - (i == 3)) > 1e-4f || fabsf(p[12 + i] + (i == 2)) > 1e-4f)
			return false; // (an affine view, w = -z)
	if (!(p[0] > 0.01f) || !(p[5] > 0.01f) || fabsf(p[1]) > 1e-4f || fabsf(p[4]) > 1e-4f || fabsf(p[3]) > 1e-4f || fabsf(p[7]) > 1e-4f)
		return false;
	memcpy(c->view, v, sizeof(c->view));
	memcpy(c->proj, p, sizeof(c->proj));
	return true;
}

//! Where the eye is, in the tracking space
static inline void qbd_eye_pos(const struct qbd_cam *c, float out[3])
{
	const float *v = c->view;
	for (int i = 0; i < 3; i++)
		out[i] = -(v[i] * v[3] + v[4 + i] * v[7] + v[8 + i] * v[11]);
}

//! How far a camera moved from `a` to `b`: in pixels of an eye `h` pixels high for what lies on the floor right under it (the nearest of
//! the surroundings), and the angle it turned, in degrees
static inline void qbd_moved(const struct qbd_cam *a, const struct qbd_cam *b, float h, float *px, float *deg)
{
	float pa[3], pb[3], d = 0, trace = 0;
	qbd_eye_pos(a, pa);
	qbd_eye_pos(b, pb);
	for (int i = 0; i < 3; i++)
		d += (pa[i] - pb[i]) * (pa[i] - pb[i]);
	for (int r = 0; r < 3; r++)
		for (int k = 0; k < 3; k++)
			trace += a->view[r * 4 + k] * b->view[r * 4 + k];
	const float height = fmaxf(0.3f, fabsf(pb[1])), c = fminf(1.0f, fmaxf(-1.0f, (trace - 1) * 0.5f));
	*px = sqrtf(d) / height * b->proj[5] * h * 0.5f;
	*deg = acosf(c) * 57.29578f;
}

//! `h` as q1d_stream_half has it: the row (x, y, 1) of the frame's NDC times it is the place, in clip coordinates, of the same far point
//! in what was drawn with the camera `was`. Their difference of position is left out (qbd_decide keeps it under a pixel or two).
static inline void qbd_map(const struct qbd_cam *now, const struct qbd_cam *was, float h[9])
{
	const float *P = now->proj, *Q = was->proj;
	const float A[9] = {1 / P[0], 0, P[2] / P[0], 0, 1 / P[5], P[6] / P[5], 0, 0, -1}; // the NDC to a direction (z = -1)
	const float C[9] = {Q[0], 0, Q[2], 0, Q[5], Q[6], 0, 0, -1};
	float R[9], T[9];
	for (int r = 0; r < 3; r++) // now's view space to was's
		for (int c = 0; c < 3; c++)
			R[r * 3 + c] = was->view[r * 4] * now->view[c * 4] + was->view[r * 4 + 1] * now->view[c * 4 + 1] +
			               was->view[r * 4 + 2] * now->view[c * 4 + 2];
	for (int r = 0; r < 3; r++)
		for (int c = 0; c < 3; c++)
			T[r * 3 + c] = R[r * 3] * A[c] + R[r * 3 + 1] * A[3 + c] + R[r * 3 + 2] * A[6 + c];
	for (int r = 0; r < 3; r++)
		for (int c = 0; c < 3; c++)
			h[c * 3 + r] = C[r * 3] * T[c] + C[r * 3 + 1] * T[3 + c] + C[r * 3 + 2] * T[6 + c];
}

//! The box lo..hi of a mesh that SteamVR's vertex shader bends to a cylinder (distort_geom_curved_vs, 2.19.3), as it is before the model's
//! matrix: the mesh's own transform (u + 48) first, a scale and a tilt, then each vertex by the angle its texture coordinate gives. Until
//! 2026-12-24 that transform was left out, and the dashboard's bar, 0.13 high, counted as 1.
static inline void qbd_bend(const float u[136], float lo[3], float hi[3])
{
	const float *M = u + 48, r = u[121], a0 = -u[123], a1 = u[122] - u[123];
	float y0 = 1e9f, y1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
	for (int k = 0; k < 8; k++) {
		const float p[3] = {k & 1 ? hi[0] : lo[0], k & 2 ? hi[1] : lo[1], k & 4 ? hi[2] : lo[2]};
		const float y = M[4] * p[0] + M[5] * p[1] + M[6] * p[2] + M[7], z = M[8] * p[0] + M[9] * p[1] + M[10] * p[2] + M[11];
		y0 = fminf(y0, y), y1 = fmaxf(y1, y);
		z0 = fminf(z0, z), z1 = fmaxf(z1, z);
	}
	// (x and z of the angles' ends, and of the middle, where it bulges; more than half a turn: all of the cylinder)
	const float at[3] = {a0, a1, a0 < 0 && a1 > 0 ? 0 : a0};
	float x[2] = {1e9f, -1e9f}, d[2] = {1e9f, -1e9f};
	for (int k = 0; k < 6; k++) {
		const float a = at[k >> 1], z = k & 1 ? z1 : z0, px = sinf(a) * (r - z), pz = r - cosf(a) * (r - z);
		x[0] = fminf(x[0], px), x[1] = fmaxf(x[1], px);
		d[0] = fminf(d[0], pz), d[1] = fmaxf(d[1], pz);
	}
	if (fmaxf(fabsf(a0), fabsf(a1)) > 1.57f) {
		const float far = fmaxf(fabsf(r - z0), fabsf(r - z1));
		x[0] = -far, x[1] = far, d[0] = r - far, d[1] = r + far;
	}
	lo[0] = x[0], lo[1] = y0, lo[2] = d[0];
	hi[0] = x[1], hi[1] = y1, hi[2] = d[1];
}

//! The part of the eye's buffer (u0, v0, u1, v1; row 0 at the top) that the box lo..hi of a draw's own coordinates covers, with the
//! draw's uniforms. False: nothing, it is behind the eye or beside its view.
static inline bool qbd_rect(const float u[48], const float lo[3], const float hi[3], float rect[4])
{
	const float *M = u, *V = u + 16, *P = u + 32, near_w = 0.02f;
	float clip[8][4], x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
	for (int k = 0; k < 8; k++) {
		const float p[3] = {k & 1 ? hi[0] : lo[0], k & 2 ? hi[1] : lo[1], k & 4 ? hi[2] : lo[2]};
		float w[3], e[3];
		for (int r = 0; r < 3; r++)
			w[r] = M[r * 4] * p[0] + M[r * 4 + 1] * p[1] + M[r * 4 + 2] * p[2] + M[r * 4 + 3];
		for (int r = 0; r < 3; r++)
			e[r] = V[r * 4] * w[0] + V[r * 4 + 1] * w[1] + V[r * 4 + 2] * w[2] + V[r * 4 + 3];
		for (int r = 0; r < 4; r++)
			clip[k][r] = P[r * 4] * e[0] + P[r * 4 + 1] * e[1] + P[r * 4 + 2] * e[2] + P[r * 4 + 3];
	}
	// the box's edges, cut where they pass behind the eye
	for (int k = 0; k < 8; k++)
		for (int axis = 0; axis < 3; axis++) {
			if (k & (1 << axis))
				continue;
			const float *a = clip[k], *b = clip[k | (1 << axis)];
			if (a[3] < near_w && b[3] < near_w)
				continue;
			for (int end = 0; end < 2; end++) {
				const float *p = end ? b : a, *q = end ? a : b;
				float x = p[0], y = p[1], w = p[3];
				if (w < near_w) {
					const float s = (near_w - q[3]) / (w - q[3]);
					x = q[0] + s * (x - q[0]);
					y = q[1] + s * (y - q[1]);
					w = near_w;
				}
				x0 = fminf(x0, x / w), x1 = fmaxf(x1, x / w);
				y0 = fminf(y0, y / w), y1 = fmaxf(y1, y / w);
			}
		}
	if (!(x0 < 1 && x1 > -1 && y0 < 1 && y1 > -1))
		return false;
	rect[0] = fmaxf(0, 0.5f + 0.5f * x0), rect[2] = fminf(1, 0.5f + 0.5f * x1);
	rect[1] = fmaxf(0, 0.5f - 0.5f * y1), rect[3] = fminf(1, 0.5f - 0.5f * y0);
	return true;
}

//! The outline (qer_add_outline) in a w x h eye of the box lo..hi of a draw's own coordinates, with the draw's uniforms: the box's edges,
//! 12 at most. 0: some of it is behind the eye, or beside it: its rectangle then (qbd_rect).
#define QBD_EDGES 12
static inline unsigned qbd_outline(const float u[48], const float lo[3], const float hi[3], int w, int h, float s[QBD_EDGES][4])
{
	const float *M = u, *V = u + 16, *P = u + 32;
	float at[8][2];
	for (int k = 0; k < 8; k++) {
		const float p[3] = {k & 1 ? hi[0] : lo[0], k & 2 ? hi[1] : lo[1], k & 4 ? hi[2] : lo[2]};
		float r[3], e[3], c[4];
		for (int i = 0; i < 3; i++)
			r[i] = M[i * 4] * p[0] + M[i * 4 + 1] * p[1] + M[i * 4 + 2] * p[2] + M[i * 4 + 3];
		for (int i = 0; i < 3; i++)
			e[i] = V[i * 4] * r[0] + V[i * 4 + 1] * r[1] + V[i * 4 + 2] * r[2] + V[i * 4 + 3];
		for (int i = 0; i < 4; i++)
			c[i] = P[i * 4] * e[0] + P[i * 4 + 1] * e[1] + P[i * 4 + 2] * e[2] + P[i * 4 + 3];
		if (!(c[3] > 0.02f))
			return 0;
		at[k][0] = (0.5f + 0.5f * c[0] / c[3]) * (float)w, at[k][1] = (0.5f - 0.5f * c[1] / c[3]) * (float)h;
	}
	unsigned n = 0;
	for (int k = 0; k < 8; k++)
		for (int axis = 0; axis < 3; axis++)
			if (!(k & (1 << axis))) {
				memcpy(s[n], at[k], sizeof(at[k]));
				memcpy(s[n++] + 2, at[k | (1 << axis)], sizeof(at[k]));
			}
	return n;
}

//! Cells more of what is drawn over the picture
static inline void qbd_cover(struct q1d_stream_half *s, const uint64_t cells[Q1D_CELL_ROWS])
{
	if (s->ncover == Q1D_COVER_ALL)
		return;
	s->ncover = 0;
	for (int y = 0; y < Q1D_CELL_ROWS; y++)
		s->ncover += (uint32_t)__builtin_popcountll(s->cells[y] |= cells[y]);
}

//! The share of a w x h eye that they cover: 1 when it is not known
static inline float qbd_cover_area(const struct q1d_stream_half *s, int w, int h)
{
	return s->ncover == Q1D_COVER_ALL ? 1 : (float)s->ncover / (float)(((w + 31) / 32) * ((h + 31) / 32));
}

//! Too much of the eye is covered for the surroundings to be drawn apart: Monado reads two pictures there, and its pass has a vsync to
//! meet. With the play area's lines and a controller over nearly the whole eye it took 5 to 6 ms instead of 2.3, and frames were late
//! (2026-12-24). At once when an eye fills up, back once it has been emptier for a while.
#define QBD_FULL 0.8f
#define QBD_FULL_BACK 0.7f
#define QBD_FULL_NS 500000000ull
struct qbd_full
{
	bool full;
	uint64_t since_ns; //!< the last time there was more than QBD_FULL_BACK
};
static inline bool qbd_full(struct qbd_full *f, float area, uint64_t now_ns)
{
	if (area > QBD_FULL)
		f->full = true;
	if (area > QBD_FULL_BACK)
		f->since_ns = now_ns;
	else if (f->full && now_ns - f->since_ns > QBD_FULL_NS)
		f->full = false;
	return f->full;
}

//! What becomes of an eye's surroundings in a frame
enum qbd_mode
{
	QBD_FRAME, //!< drawn into the frame, as SteamVR does
	QBD_DRAW,  //!< drawn into a buffer of their own, for this frame and the next ones
	QBD_KEEP,  //!< the last such buffer is shown, nothing is drawn
};

//! What a draw is for
enum qbd_is
{
	QBD_IS_OVER,     //!< the frame's own, over the surroundings
	QBD_IS_BACK,     //!< the surroundings', into the pass that is open now
	QBD_IS_LEFT_OUT, //!< the surroundings', not drawn
};

// The play area's walls (2026-12-25). Near an edge SteamVR draws lines all over the view, 45 meshes an eye. As something "over the surroundings"
// they covered all of an eye: the surroundings went back into the frame, for as long as there were walls, and with them every panel that
// Monado reads itself (quest1_pagecut.c). A frame took 10 to 13 ms of GPU for 5.7, at 104 Hz 52 to 75 frames a second. They stand still in the room as
// the surroundings do, so they are drawn with them, into the same buffer. What lies over them is what lies over the surroundings: a panel hides a
// wall that is nearer than it, as with a stream's picture (quest1_walls.c).

//! What becomes of a mesh of the walls in an eye whose surroundings (`seen`: some were drawn before it) go the way m
static inline enum qbd_is qbd_wall(bool seen, enum qbd_mode m)
{
	return !seen || m == QBD_FRAME ? QBD_IS_OVER : m == QBD_KEEP ? QBD_IS_LEFT_OUT : QBD_IS_BACK;
}

//! For how many frames they are shown. Two: one eye's in a frame, the other's in the next, so every frame costs the GPU the same. With
//! three at 104 Hz (one eye's, the other's, none) the frames were ready up to 2 ms apart, and one in ten missed the time Monado takes
//! them at (2026-12-24). The aurora drifts slowly: 36 pictures of it a second at 72 Hz, 52 at 104.
#define QBD_FRAMES 2u
//! How many pixels off what lies nearest may be because the head moved since, and how far it may have turned (the eye's edge is stretched
//! over what the turn uncovers), in one of the panels' periods: a standing head at 0.36 m/s, a sitting one at 0.26
#define QBD_PX 1.5f
#define QBD_DEG 2.0f

// Too fast is a matter of the head's speed, not of the frames' (2026-12-25). It was counted from frame to frame: when the GPU had no time and frames came
// at 60 a second for 104, each held 1.7 times the movement, so more of them had the surroundings drawn into them, 4 ms each, and fewer came still.
// A recorded head, sitting, 1.2 m above the floor: 6 % of the frames at 104 a second, 19 % at 70, 29 % at 55; counted by time 5 % at any rate.

//! The time from frame to frame, averaged over ~8 of them, after one that came `dt` later than the last
static inline float qbd_every(float every, uint64_t dt)
{
	const float d = dt > 100000000ull ? 1e8f : (float)dt;
	return every > 0 ? every + (d - every) / 8 : d;
}
//! What of a movement from frame to frame falls into one period of the panels
static inline float qbd_pace(float every, uint64_t per) { return per && every > (float)per ? (float)per / every : 1; }

struct qbd_state
{
	bool have;            //!< a buffer holds them
	bool freebuf;         //!< there is one to draw them into again
	unsigned age;         //!< frames since they were drawn
	float px, deg;        //!< moved since then (qbd_moved), up to the frame before
	float step_px, step_deg; //!< and from the frame before that one to it: this frame moves about as much
	bool other_draws;     //!< the other eye's are drawn again in this frame: not both, a frame's GPU time stays even
};

static inline enum qbd_mode qbd_decide(const struct qbd_state *s)
{
	const float px = s->px + s->step_px, deg = s->deg + s->step_deg;
	const bool good = s->have && px <= QBD_PX && deg <= QBD_DEG;
	if (good && (s->age < QBD_FRAMES || (s->other_draws && s->age <= QBD_FRAMES)))
		return QBD_KEEP;
	if (s->step_px > QBD_PX || s->step_deg > QBD_DEG)
		return QBD_FRAME; // they would be drawn again every frame: a buffer of their own costs more
	if (s->freebuf)
		return QBD_DRAW;
	return good && s->age < 2 * QBD_FRAMES ? QBD_KEEP : QBD_FRAME;
}
