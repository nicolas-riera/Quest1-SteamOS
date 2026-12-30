// quest1_ctrls_fit.h: the controllers and their laser taken out of vrcompositor's frames and drawn by the layer at each of the panels' vsyncs
// (quest1_ctrls.c): where a draw of vrcompositor's sits in the hand, and where it is for another pose of the hand and the head.
// No Vulkan in here: test_ctrls_fit.c checks it on the PC (tests/test_native.py).
//
// Matrices are 3x4, row-major, for column vectors. Three spaces:
// - SteamVR's room, which vrcompositor's draws and views are in;
// - the driver's (quest1_ctrl_pose.h), which the poses are in. From one to the other it is a fixed way: a turn and a step;
// - the hand's: SteamVR's raw pose of the controller. What hangs on it stays where it is in there.
#pragma once

#include "../steamvr-quest1/quest1_ctrl_pose.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

//! r = a * b (r may be one of them)
static inline void q1k_mul(const float a[12], const float b[12], float r[12])
{
	float t[12];
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 4; j++)
			t[4 * i + j] = a[4 * i] * b[j] + a[4 * i + 1] * b[4 + j] + a[4 * i + 2] * b[8 + j] + (j == 3 ? a[4 * i + 3] : 0);
	memcpy(r, t, sizeof(t));
}

//! The inverse, whatever the scale. False: there is none
static inline bool q1k_inv(const float m[12], float r[12])
{
	const float a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], i = m[10];
	const float A = e * i - f * h, B = f * g - d * i, C = d * h - e * g, det = a * A + b * B + c * C;
	if (!(fabsf(det) > 1e-12f))
		return false;
	const float k = 1 / det;
	const float t[12] = {A * k, (c * h - b * i) * k, (b * f - c * e) * k, 0, B * k, (a * i - c * g) * k, (c * d - a * f) * k, 0,
	                     C * k, (b * g - a * h) * k, (a * e - b * d) * k, 0};
	const float p[3] = {m[3], m[7], m[11]};
	memcpy(r, t, sizeof(t));
	for (int j = 0; j < 3; j++)
		r[4 * j + 3] = -(t[4 * j] * p[0] + t[4 * j + 1] * p[1] + t[4 * j + 2] * p[2]);
	return true;
}

//! How far apart two of them are: the turn (degrees, of their directions) and the step (metres)
static inline void q1k_apart(const float a[12], const float b[12], float *deg, float *m)
{
	float cosine = 0, d = 0;
	for (int c = 0; c < 3; c++) {
		float ab = 0, aa = 0, bb = 0;
		for (int r = 0; r < 3; r++) {
			ab += a[4 * r + c] * b[4 * r + c];
			aa += a[4 * r + c] * a[4 * r + c];
			bb += b[4 * r + c] * b[4 * r + c];
		}
		cosine += aa > 1e-12f && bb > 1e-12f ? ab / sqrtf(aa * bb) : 1;
	}
	for (int r = 0; r < 3; r++)
		d += (a[4 * r + 3] - b[4 * r + 3]) * (a[4 * r + 3] - b[4 * r + 3]);
	const float half = sqrtf(fmaxf(0, (3 - cosine) / 4)); // (the cosines of a turn's three axes add up to 1 + 2 cos)
	*deg = 2 * asinf(half < 1 ? half : 1) * 57.29578f;
	*m = sqrtf(d);
}

static inline bool q1k_near(const float a[12], const float b[12], float deg, float m)
{
	float x, y;
	q1k_apart(a, b, &x, &y);
	return x <= deg && y <= m; // (not a number: false)
}

// --- from SteamVR's room to the driver's space -----------------------------------------------------------------------------------------
//
// A frame's head is known in both: vrcompositor's views, and the pose the driver gave for that frame, which is not predicted any further. So each
// frame gives the way exactly. It changes when the user recentres, or the play area is found again: three frames that agree, then.

#define Q1K_AGREE 3
struct q1k_way
{
	bool known;
	float way[12], next[12];
	unsigned n; //!< frames in a row that agree on `next`
};

//! From a frame: `head`, its pose in the driver's space; `view`, the room to the middle of the eyes
static inline void q1k_way_look(struct q1k_way *w, const float head[12], const float view[12])
{
	float a[12];
	q1k_mul(head, view, a);
	w->n = w->n && q1k_near(a, w->next, 0.2f, 0.004f) ? w->n + 1 : 1;
	memcpy(w->next, a, sizeof(a));
	if (w->n >= Q1K_AGREE) {
		memcpy(w->way, a, sizeof(a));
		w->known = true;
	}
}

//! The two eyes' views to that of the middle between them, and where each sits from there. False: they do not look the same way
static inline bool q1k_eyes(const float view[2][12], float middle[12], float eye[2][3])
{
	for (int r = 0; r < 3; r++)
		for (int c = 0; c < 4; c++) {
			if (c < 3 && !(fabsf(view[0][4 * r + c] - view[1][4 * r + c]) < 2e-3f))
				return false;
			middle[4 * r + c] = 0.5f * (view[0][4 * r + c] + view[1][4 * r + c]);
		}
	for (int e = 0; e < 2; e++)
		for (int r = 0; r < 3; r++)
			eye[e][r] = middle[4 * r + 3] - view[e][4 * r + 3];
	return fabsf(eye[0][0] - eye[1][0]) < 0.1f;
}

// --- where the controller's model sits in the hand ------------------------------------------------------------------------------------
//
// vrcompositor drew it for a pose that SteamVR predicted, for a moment that is not known to the millisecond: with the hand moving, a frame shows it
// off by some of that motion. With the hand still it is exact. So the frame with the least motion counts, until another one is as good.

//! A model as near as this to a hand's pose is the controller's: SteamVR draws it at that pose, for a moment that is a little off with the hand moving
#define Q1K_MODEL_DEG 25.0f
#define Q1K_MODEL_M 0.10f
#define Q1K_SLACK_S 0.012f     //!< a frame's pose may be of another moment by so much
#define Q1K_SAME_DEG 0.3f
#define Q1K_SAME_M 0.002f
#define Q1K_OFF_NS 250000000ull //!< off by more than the motion explains for so long: it sits elsewhere now (another model, another calibration)
#define Q1K_SURE_DEG 3.0f       //!< not taken over from vrcompositor before it is known to this
#define Q1K_SURE_M 0.012f

struct q1k_seat
{
	bool have;
	float in[12];   //!< the model in the hand
	float deg, m;   //!< how far off it can be
	uint64_t at_ns, off_ns;
};

//! How far off a frame can show what hangs on a hand that moves with `p`'s velocities
static inline void q1k_slack(const struct q1_ctrl_pose *p, float *deg, float *m)
{
	const float v = sqrtf(p->vel[0] * p->vel[0] + p->vel[1] * p->vel[1] + p->vel[2] * p->vel[2]);
	const float w = sqrtf(p->ang[0] * p->ang[0] + p->ang[1] * p->ang[1] + p->ang[2] * p->ang[2]) * 57.29578f;
	*deg = Q1K_SAME_DEG + 2 * w * Q1K_SLACK_S; // (SteamVR gets half of the velocities)
	*m = Q1K_SAME_M + 2 * v * Q1K_SLACK_S;
}

//! What a frame says: the model at `in`, the hand moving with `p`'s velocities
static inline void q1k_seat_look(struct q1k_seat *s, const float in[12], const struct q1_ctrl_pose *p, uint64_t now)
{
	float deg, m;
	q1k_slack(p, &deg, &m);
	const bool agrees = s->have && q1k_near(in, s->in, deg + s->deg, m + s->m);
	if (agrees)
		s->off_ns = 0;
	else if (s->have && !s->off_ns)
		s->off_ns = now;
	const bool elsewhere = s->have && !agrees && now - s->off_ns > Q1K_OFF_NS;
	const float is = deg / Q1K_SURE_DEG + m / Q1K_SURE_M, was = s->deg / Q1K_SURE_DEG + s->m / Q1K_SURE_M;
	if (!s->have || elsewhere || (agrees && is <= was * 1.05f)) {
		memcpy(s->in, in, sizeof(s->in));
		s->deg = deg;
		s->m = m;
		s->have = true;
		s->at_ns = now;
		s->off_ns = 0;
	}
}

static inline bool q1k_seat_sure(const struct q1k_seat *s) { return s->have && s->deg <= Q1K_SURE_DEG && s->m <= Q1K_SURE_M; }

// Whose a laser is. By the hand nearest to where it starts, until 2026-12-27: with a hand's controller unknown to the layer (a Windows Mixed
// Reality one's poses were not shared), or another one held against its tip, the laser was hung on the wrong hand and moved with it
// (worn). It sits as firmly in its hand as the model: a hand has it once it has kept its place there for a while, and one that keeps its place
// in neither is vrcompositor's to draw. (What it is held against does not follow it: a hand that moves away slowly would keep it.)

#define Q1K_BEAM_M 0.3f           //!< it starts no further from its hand
#define Q1K_BEAM_NS 500000000ull  //!< ... and keeps its place there for so long

struct q1k_ray
{
	bool have;
	float in[12], deg, m; //!< the laser in the hand, and how far off it can be
	uint64_t from_ns, seen_ns; //!< since when it is there, and when it was last
};

//! `in`: where a laser is from each hand (have: the hands with a pose). The hand, -1: neither's
static inline int q1k_beam_hand(struct q1k_ray ray[2], const bool have[2], const float in[2][12], const struct q1_ctrl_pose p[2], uint64_t now)
{
	int hand = -1, near = -1;
	float best = INFINITY, least = Q1K_BEAM_M, deg[2] = {0}, m[2] = {0};
	for (int k = 0; k < 2; k++) {
		const float far = have[k] ? sqrtf(in[k][3] * in[k][3] + in[k][7] * in[k][7] + in[k][11] * in[k][11]) : INFINITY;
		if (!(far < Q1K_BEAM_M))
			continue;
		q1k_slack(&p[k], &deg[k], &m[k]);
		if (far < least)
			least = far, near = k;
		float d, s;
		q1k_apart(in[k], ray[k].in, &d, &s);
		if (ray[k].have && d <= deg[k] + ray[k].deg && s <= m[k] + ray[k].m && d / Q1K_SURE_DEG + s / Q1K_SURE_M < best)
			best = d / Q1K_SURE_DEG + s / Q1K_SURE_M, hand = k;
	}
	const bool fits = hand >= 0;
	hand = fits ? hand : near;
	if (hand < 0)
		return -1;
	struct q1k_ray *r = &ray[hand];
	if (fits) {
		r->seen_ns = now;
		if (deg[hand] / Q1K_SURE_DEG + m[hand] / Q1K_SURE_M < r->deg / Q1K_SURE_DEG + r->m / Q1K_SURE_M) {
			memcpy(r->in, in[hand], sizeof(r->in));
			r->deg = deg[hand], r->m = m[hand];
		}
		return now - r->from_ns >= Q1K_BEAM_NS ? hand : -1;
	}
	if (!r->have || now - r->from_ns < Q1K_BEAM_NS || now - r->seen_ns > Q1K_OFF_NS) { // (one that was there for long may only be off for a moment)
		*r = (struct q1k_ray){.have = true, .deg = deg[hand], .m = m[hand], .from_ns = now, .seen_ns = now};
		memcpy(r->in, in[hand], sizeof(r->in));
	}
	return -1;
}

// --- the laser -----------------------------------------------------------------------------------------------------------------------
//
// SteamVR draws a unit cylinder from the hand's tip along -z, as long as the way to the panel it meets, and a dot there: a small quad that lies on the panel.
// With the hand elsewhere the ray meets the panel elsewhere: in the dot's plane, which a bent panel leaves by little in one frame.

#define Q1K_DOT_M 0.12f    //!< a dot is no larger,
#define Q1K_DOT_OFF_M 0.03f //!< ... and no further from the ray's end

//! The box of the laser's vertices
static inline bool q1k_is_beam(const float lo[3], const float hi[3])
{
	return fabsf(lo[0] + 0.5f) < 0.01f && fabsf(lo[1] + 0.5f) < 0.01f && fabsf(lo[2] + 1) < 0.01f && fabsf(hi[0] - 0.5f) < 0.01f && fabsf(hi[1] - 0.5f) < 0.01f &&
	       fabsf(hi[2]) < 0.01f;
}

//! A laser that would fill an eye's picture: `ray` places it in the view of the middle between the eyes, `eye` is where each sits from there. It is a few millimetres
//! wide and starts at a hand, so it has nothing to do nearer than this to an eye, nor any wider: as SteamVR recentres its room, one of its frames has the
//! laser at its place in the old room, seen from the new one (2026-12-30, #303), and that can be anywhere. Not a number: true
#define Q1K_FACE_M 0.07f
#define Q1K_WIDE_M 0.03f
static inline bool q1k_in_face(const float ray[12], const float eye[2][3])
{
	const float d[3] = {-ray[2], -ray[6], -ray[10]}, dd = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
	for (int c = 0; c < 2; c++)
		if (!(ray[c] * ray[c] + ray[4 + c] * ray[4 + c] + ray[8 + c] * ray[8 + c] < Q1K_WIDE_M * Q1K_WIDE_M))
			return true;
	for (int e = 0; e < 2; e++) {
		const float o[3] = {ray[3] - eye[e][0], ray[7] - eye[e][1], ray[11] - eye[e][2]};
		float k = dd > 0 ? -(o[0] * d[0] + o[1] * d[1] + o[2] * d[2]) / dd : 0, off = 0;
		k = k < 0 ? 0 : k > 1 ? 1 : k;
		for (int r = 0; r < 3; r++)
			off += (o[r] + k * d[r]) * (o[r] + k * d[r]);
		if (!(off > Q1K_FACE_M * Q1K_FACE_M))
			return true;
	}
	return false;
}

//! How far m's origin is from p
static inline float q1k_off(const float m[12], const float p[3])
{
	const float x = m[3] - p[0], y = m[7] - p[1], z = m[11] - p[2];
	return sqrtf(x * x + y * y + z * z);
}

//! How long it is now, as a share of what it was: `beam` places it (its hand at the new pose), `dot` lies where the old one ended. The dot's new place into
//! `at`. False: the ray goes past, or along the panel
static inline bool q1k_beam(const float beam[12], const float dot[12], float *share, float at[3])
{
	float n[3] = {dot[2], dot[6], dot[10]}; // (the quad's z axis; one without a depth has none: across the other two)
	if (n[0] * n[0] + n[1] * n[1] + n[2] * n[2] < 1e-12f) {
		n[0] = dot[4] * dot[9] - dot[8] * dot[5];
		n[1] = dot[8] * dot[1] - dot[0] * dot[9];
		n[2] = dot[0] * dot[5] - dot[4] * dot[1];
	}
	const float d[3] = {-beam[2], -beam[6], -beam[10]};
	const float down = d[0] * n[0] + d[1] * n[1] + d[2] * n[2];
	const float far = (dot[3] - beam[3]) * n[0] + (dot[7] - beam[7]) * n[1] + (dot[11] - beam[11]) * n[2];
	const float s = far / down;
	if (!(s > 0.3f && s < 3)) // (not a number, too)
		return false;
	*share = s;
	for (int r = 0; r < 3; r++)
		at[r] = beam[4 * r + 3] + s * d[r];
	return true;
}

// --- a depth that is hardly ever cleared -------------------------------------------------------------------------------------------------
//
// Each picture is drawn into a slice of the depth's range that is nearer than the one before: whatever that left there is behind. Once in Q1K_SLICES pictures
// the range is used up, and all of it is cleared.

#define Q1K_SLICES 32

//! 1: with this VkCompareOp less is nearer, -1: more is, 0: neither
static inline int q1k_slice_way(int op) { return op == 1 || op == 3 ? 1 : op == 4 || op == 6 ? -1 : 0; }

//! The range for the k-th picture after a clear: a viewport's minDepth and maxDepth
static inline void q1k_slice(unsigned k, int way, float *z0, float *z1)
{
	const float s = 1.0f / Q1K_SLICES, at = (float)(k % Q1K_SLICES) * s;
	*z0 = way > 0 ? 1 - at - s : at;
	*z1 = *z0 + s;
}

// --- which frames ---------------------------------------------------------------------------------------------------------------------------

//! Whether a frame may be without them. A stream's: once its pictures go by themselves, or its frame is bound to its own picture's moment (quest1_live.c). One without
//! a stream: always (2026-12-25: with a menu over SteamVR's home the GPU is as full: 56 to 82 frames of vrcompositor's a second with Steam's page or the
//! settings in use, 57 to 72 with the desktop, where Monado's warp had 103.7). An app of the headset's own draws its hands itself: none are looked for there.
static inline bool q1k_may(bool streams, bool live) { return !streams || live; }

//! Whether Monado is to put them over the frame it is given (q1d_msg::ctrls): they were left out of it, and what lies under it is nothing, SteamVR's own
//! surroundings, or a stream whose pictures go by themselves
static inline bool q1k_over(bool left_out, int under, bool live, bool surroundings) { return left_out && (under < 0 || live || surroundings); }

// --- the stream comes first -----------------------------------------------------------------------------------------------------------------
//
// The controllers' picture stands on the GPU's top ring beside the stream's copy and Monado's warp. With the room view these two take 8 of the 9.6 ms of a period at
// 104 Hz, and the first version, 1 ms more, took the stream from 99 to 87 pictures a second with 230 to 490 late commits in 14 s (2026-12-25). So the
// controllers give way: vrcompositor draws them again,
// - where a vsync has no room for them. Steam's page leaves 1.6 to 2.6 ms, the room view 0.3 to 1.1. By the median of the last 1.5 s, in tenths: one warp of 12 ms
//   had an average over a third of a second say that there was none (2026-12-25, a run of 18 late commits on Steam's page), and they were gone for 2 s;
// - where they make commits late. Late ones come without them as well: 3 to 9 at once now and then, and runs of 80 in 2 s with the room view, as many as
//   with them. A rule that counted three in a second blamed the controllers for these, and waited up to 32 s each time: 35 pictures of them a second
//   for the 98 that the same scene had held (2026-12-25). So a run of late commits makes them step aside for a moment, which says how it is without them:
//   as bad, and they are back at once, that rate being what is usual here for a while; better, and it was them.

#define Q1K_ROOM_MS 1.2f       //!< less than this left of a period: vrcompositor draws them
#define Q1K_ROOM_BACK_MS 1.5f  //!< more than this: they are back
#define Q1K_ROOM_TENTHS 15
#define Q1K_LATE 25.0f         //!< late commits a second, above twice the usual: do they come from the controllers? (13 to 22 at once come without them too)
#define Q1K_LATE_OWN 7.0f      //!< as many a second without them: no
#define Q1K_ASK_NS 1500000000ull  //!< how long that is looked at
#define Q1K_HOLD_NS 2000000000ull //!< they give way for so long at least,
#define Q1K_HOLD_MOST_NS 8000000000ull //!< ... and this at most
#define Q1K_USUAL_MS 20000.0f  //!< the usual rate fades within this

struct q1k_give
{
	bool gives; //!< vrcompositor draws them
	bool begun, asking;
	bool counted;      //!< `said` is the last vsync's. Unset after a pause, whose late commits say nothing: nobody drew then
	uint32_t said;
	float room;    //!< ms left of a period: the median of `tenth`
	float tenth[Q1K_ROOM_TENTHS], sum; //!< ... the average of each of the last tenths of a second; the one that runs: its sum,
	unsigned at, nsum;                 //!< ... and how many it has
	uint64_t tenth_ns;
	float late;    //!< late commits, fading within a second: their rate
	float usual;   //!< ... that rate without the controllers, as last seen
	unsigned seen; //!< late commits since the question
	uint64_t since_ns, hold_ns;
};

//! At each vsync: what is left of the period beside the warp, the stream's copy and one picture of the controllers (ms), and Monado's late commits
//! since it began. True: vrcompositor draws them
static inline bool q1k_give_look(struct q1k_give *g, float room, uint32_t said, float per_ms, uint64_t now)
{
	const uint32_t late = g->counted ? said - g->said : 0;
	if (!g->begun)
		*g = (struct q1k_give){.begun = true, .room = room, .since_ns = now, .hold_ns = Q1K_HOLD_NS};
	g->said = said;
	g->counted = true;
	if (!g->nsum++)
		g->tenth_ns = now;
	g->sum += room;
	if (now - g->tenth_ns >= 100000000ull) {
		g->tenth[g->at++ % Q1K_ROOM_TENTHS] = g->sum / (float)g->nsum;
		g->sum = 0, g->nsum = 0;
		float s[Q1K_ROOM_TENTHS];
		const unsigned n = g->at < Q1K_ROOM_TENTHS ? g->at : Q1K_ROOM_TENTHS;
		for (unsigned i = 0; i < n; i++) {
			unsigned k = i;
			for (; k && s[k - 1] > g->tenth[i]; k--)
				s[k] = s[k - 1];
			s[k] = g->tenth[i];
		}
		g->room = s[n / 2];
	}
	g->late += (float)late - g->late * per_ms * 1e-3f;
	g->usual -= g->usual * per_ms / Q1K_USUAL_MS;
	const uint64_t been = now - g->since_ns;
	if (!g->gives) {
		const bool tight = g->room < Q1K_ROOM_MS;
		if (!tight && g->late < Q1K_LATE + 2 * g->usual)
			return false;
		if (been > 2 * Q1K_HOLD_MOST_NS) // (it went well for long)
			g->hold_ns = Q1K_HOLD_NS;
		g->gives = true;
		g->asking = !tight;
	} else if (g->asking) {
		g->seen += late;
		if (been < Q1K_ASK_NS)
			return true;
		g->asking = false;
		const float rate = (float)g->seen * 1e9f / (float)been;
		if (rate < Q1K_LATE_OWN) { // it was them
			g->hold_ns = g->hold_ns < Q1K_HOLD_MOST_NS ? 2 * g->hold_ns : g->hold_ns;
			return true;
		}
		g->usual = rate;
		g->gives = false;
	} else if (been > g->hold_ns && g->room > Q1K_ROOM_BACK_MS && g->late < Q1K_LATE_OWN + 2 * g->usual) {
		g->gives = false;
	} else {
		return true;
	}
	g->since_ns = now;
	g->seen = 0;
	g->late = 0;
	return g->gives;
}

// --- the eyes' picture ---------------------------------------------------------------------------------------------------------------

//! A part of the hand (`in`: to the hand's space) as an eye sees it, into a: hand and head at the poses given, the eye `off` from the head's middle
static inline bool q1k_seen(const float head[12], const float off[3], const float hand[12], const float in[12], float a[12])
{
	float eye[12];
	memcpy(eye, head, sizeof(eye));
	for (int r = 0; r < 3; r++)
		eye[4 * r + 3] += head[4 * r] * off[0] + head[4 * r + 1] * off[1] + head[4 * r + 2] * off[2];
	if (!q1k_inv(eye, a))
		return false;
	q1k_mul(a, hand, a);
	q1k_mul(a, in, a);
	return true;
}

//! That (a), with the eye's projection (4x4, row-major), to clip coordinates. False: not a number
static inline bool q1k_clip(const float proj[16], const float a[12], float clip[16])
{
	bool ok = true;
	for (int r = 0; r < 4; r++)
		for (int c = 0; c < 4; c++) {
			clip[4 * r + c] = proj[4 * r] * a[c] + proj[4 * r + 1] * a[4 + c] + proj[4 * r + 2] * a[8 + c] + (c == 3 ? proj[4 * r + 3] : 0);
			ok = ok && isfinite(clip[4 * r + c]);
		}
	return ok;
}
