// SPDX-License-Identifier: MIT
/*
 * The room tied to spatial anchors (docs/boundary.md "The room tied to anchors, as on Meta's OS").
 *
 * The engine locates every anchor from the landmarks around it (libossdk MapManager v13 getAnchorStates, a
 * seqlock copy of shared memory, no binder). q1anchord persists the map's world anchor (WORLD_UUID) and places
 * more anchors around the room (ROOM_UUIDS). Each of them that is located gets a reference pose the first time it is
 * seen while the room is known to be right: T_room_anchor. Afterwards the correction C = T_room_engine, estimated
 * from the located anchors (nearest weighted most), is applied to every pose q1trackd publishes, so SteamVR, Monado,
 * the chaperone, passthrough and the stream all see the room where it was. C moves slowly toward its target (a
 * small error is imperceptible) and snaps only for a large one.
 *
 * Frames, measured 2026-12-01 (headset still on a table): the head poses and the anchor poses of AnchorStates
 * (T_submap * T_submap_anchor) are in the same frame E, the gravity-aligned root of the engine's current map
 * context: the saved map's world anchor sits at E's origin pitched 23 degrees (the head's pitch when it was placed),
 * exactly the engine's own "T_gravityAlignedRoot_anchor" dump, and placeAnchor returns poses in it. The first
 * version expressed the corrections in the world anchor's (pitched) frame and applied them in E: harmless while C
 * stayed the identity (it did: one anchor, consistent), but a real correction would have tilted the floor. Now
 * everything is in E, and the world anchor is a reference like the others.
 *
 * When E itself changes (the engine falls into a temporary map context after a tracking loss, then relocalizes),
 * the head pose jumps by metres while the head did not move (2026-12-01, sleep/wake of the tracking on a table:
 * 1.37 m and 95 degrees, then two more jumps within a second). While the room was right just before and tracking
 * stayed continuous, such a jump is absorbed into C (the room stays where it was, the head moves on with the
 * engine's odometry), until anchors or the saved map give the target again; then C slews (or snaps) to it. After a
 * gap in tracking (standby, cameras covered) nothing is carried: the head may have moved meanwhile.
 *
 * E is gravity-aligned in every context, so C is a heading and a place, never a slope. Until 2026-12-23 a jump was
 * absorbed whole: at the headset being put on, two "jumps" of a few degrees went into C, and the whole VR world leant by
 * up to 8.7 degrees for 50 s. The slope of C is now held under ROOM_TILT_DEG (enough to hide two submaps that
 * disagree a little) and always goes back to none, target or not; it turns about the head, which stays where it is.
 *
 * Pose7 = quaternion x,y,z,w then position x,y,z (OVR::Pose<float> layout).
 */
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#include "q1track_shm.h"

struct pose7 {
	float q[4];
	float p[3];
};

static void q_mul(const float *a, const float *b, float *o)
{
	float x = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
	float y = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
	float z = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
	float w = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
	o[0] = x, o[1] = y, o[2] = z, o[3] = w;
}

static void q_rot(const float *q, const float *v, float *o)
{
	float u[3] = {q[0], q[1], q[2]}, w = q[3];
	float c[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
	float d[3] = {u[1] * c[2] - u[2] * c[1], u[2] * c[0] - u[0] * c[2], u[0] * c[1] - u[1] * c[0]};
	for (int i = 0; i < 3; i++)
		o[i] = v[i] + 2 * (w * c[i] + d[i]);
}

static void q_norm(float *q)
{
	float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
	if (n < 1e-6f) {
		q[0] = q[1] = q[2] = 0, q[3] = 1;
		return;
	}
	for (int i = 0; i < 4; i++)
		q[i] /= n;
}

static struct pose7 p_ident(void)
{
	struct pose7 r;
	memset(&r, 0, sizeof(r));
	r.q[3] = 1;
	return r;
}

static struct pose7 p_mul(struct pose7 a, struct pose7 b)
{
	struct pose7 r;
	float t[3];
	q_mul(a.q, b.q, r.q);
	q_norm(r.q);
	q_rot(a.q, b.p, t);
	for (int i = 0; i < 3; i++)
		r.p[i] = a.p[i] + t[i];
	return r;
}

static struct pose7 p_inv(struct pose7 a)
{
	struct pose7 r;
	float c[4] = {-a.q[0], -a.q[1], -a.q[2], a.q[3]}, t[3];
	memcpy(r.q, c, sizeof(c));
	q_rot(c, a.p, t);
	for (int i = 0; i < 3; i++)
		r.p[i] = -t[i];
	return r;
}

static float q_angle_deg(const float *a, const float *b) /* angle between two rotations */
{
	float d = fabsf(a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]);
	if (d > 1)
		d = 1;
	return 2 * acosf(d) * 57.29578f;
}

/* ---- engine anchor states (AnchorStates v13, 2000 bytes) ---- */
#define AS_SUBMAPS 0x28
#define AS_ANCHORS 0x258
#define AS_MAXANCH 25
#define AS_MAXSUB 10

struct eng_anchor {
	int64_t handle;
	uint8_t uuid[16];
	int located;
	struct pose7 odo; /* T_E_anchor: the anchor in the frame the head poses are in (see the top) */
};

struct eng_state {
	int ok;
	uint64_t nsub;
	int reloc;
	int have_odo_uuid;
	struct eng_anchor a[AS_MAXANCH];
};

static void parse_anchor_states(const uint8_t *b, struct eng_state *s)
{
	memset(s, 0, sizeof(*s));
	uint64_t nsub;
	memcpy(&nsub, b + 0x10, 8);
	if (nsub > AS_MAXSUB)
		return;
	s->nsub = nsub;
	s->reloc = b[0x20] != 0;
	for (int i = 0; i < AS_MAXANCH; i++) {
		const uint8_t *a = b + AS_ANCHORS + 0x38 * i;
		struct eng_anchor *o = &s->a[i];
		memcpy(&o->handle, a, 8);
		memcpy(o->uuid, a + 8, 16);
		uint8_t si = a[0x34];
		if (o->handle == -1 || si >= nsub)
			continue;
		struct pose7 ts, os;
		memcpy(&ts, a + 0x18, 28);
		memcpy(&os, b + AS_SUBMAPS + 0x38 * si + 0x18, 28);
		o->odo = p_mul(os, ts);
		o->located = 1;
	}
	s->ok = 1;
}

/* ---- reference poses (room frame), persisted next to the map files ---- */
#define ROOM_MAX 16
#define ROOM_REFS "/data/misc/tracking/room-anchors.bin"
#define ROOM_UUIDS "/data/misc/tracking/room-anchors.uuid"
#define WORLD_UUID "/data/misc/tracking/world-anchor.uuid"
#define MAP_STATE "/run/q1track/map-state" /* q1anchord: "tracking" = the saved map (or none yet) tracks well */
#define ROOM_MAGIC 0x32524d51u /* "QMR2": references in E (the first version's "QMR1" ones were in the world anchor's frame) */

#define ROOM_SLOW 16 /* samples: 32 ms */
struct room_ref {
	uint8_t uuid[16];
	struct pose7 t_room_anchor;
};

struct room {
	struct room_ref ref[ROOM_MAX];
	int nref;
	struct pose7 c;       /* applied T_room_E */
	int have_c;           /* always 1: C starts as the identity (the room is the saved map's frame) */
	int used;             /* anchors used by the last update */
	int target;           /* 0 none, 1 anchors, 2 the saved map's own frame (map-state tracking, no anchor located) */
	float err_m, err_deg; /* applied vs target at the last update */
	uint8_t world[16];
	int have_world;
	int64_t last_ns;
	/* continuity (room_track) */
	struct pose7 prev;       /* last raw head pose (E) */
	float prev_v[3], prev_w; /* its linear velocity and angular speed (rad/s) */
	int64_t prev_ns, lost_ns;
	int have_prev, carry;    /* carry: the room was right and tracking stayed continuous since: frame jumps are absorbed */
	float slow[ROOM_SLOW][3]; /* what the last samples were off, for a step spread over several */
	int slow_at, slow_n;
	int slides;              /* those of 2 cm and more, not absorbed (counted for the log) */
	int jumps;               /* absorbed since start */
	float jump_m, jump_deg;  /* the last one */
};

static int hexval(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* "e565e1bf-..." -> 16 bytes in text order; returns 0 on success */
static int uuid_parse(const char *s, uint8_t *out)
{
	int n = 0;
	for (; *s && n < 32; s++) {
		if (*s == '-')
			continue;
		int h = hexval(s[0]), l = s[1] ? hexval(s[1]) : -1;
		if (h < 0 || l < 0)
			return -1;
		out[n / 2] = (uint8_t)(h * 16 + l);
		n += 2;
		s++;
	}
	return n == 32 ? 0 : -1;
}

/* reads a text file of uuids, one per line; returns the count */
static int uuids_read(const char *path, uint8_t (*out)[16], int max)
{
	char buf[2048];
	FILE *f = fopen(path, "r");
	if (!f)
		return 0;
	size_t n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = 0;
	int c = 0;
	for (char *p = buf; *p && c < max;) {
		char *e = strchr(p, '\n');
		if (e)
			*e = 0;
		if (uuid_parse(p, out[c]) == 0)
			c++;
		if (!e)
			break;
		p = e + 1;
	}
	return c;
}

/* whether q1anchord says the saved map (or, with none saved yet, the only one) is the current one and tracks well */
static int map_tracking(void)
{
	char buf[16];
	FILE *f = fopen(MAP_STATE, "r");
	if (!f)
		return 0;
	size_t n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[n] = 0;
	return !strncmp(buf, "tracking", 8);
}

static void room_load(struct room *r)
{
	memset(r, 0, sizeof(*r));
	r->c = p_ident();
	r->have_c = 1;
	FILE *f = fopen(ROOM_REFS, "rb");
	if (!f)
		return;
	uint32_t hdr[2];
	if (fread(hdr, 4, 2, f) == 2 && hdr[0] == ROOM_MAGIC && hdr[1] <= ROOM_MAX)
		r->nref = (int)fread(r->ref, sizeof(struct room_ref), hdr[1], f);
	fclose(f);
}

static void room_save(const struct room *r)
{
	FILE *f = fopen(ROOM_REFS ".tmp", "wb");
	if (!f)
		return;
	uint32_t hdr[2] = {ROOM_MAGIC, (uint32_t)r->nref};
	fwrite(hdr, 4, 2, f);
	fwrite(r->ref, sizeof(struct room_ref), r->nref, f);
	fclose(f);
	rename(ROOM_REFS ".tmp", ROOM_REFS);
}

static const struct pose7 *room_ref_find(const struct room *r, const uint8_t *uuid)
{
	for (int i = 0; i < r->nref; i++)
		if (!memcmp(r->ref[i].uuid, uuid, 16))
			return &r->ref[i].t_room_anchor;
	return NULL;
}

/* The saved map changed (cleared, or a new one persisted): the old references mean nothing in it. */
static void room_world_changed(struct room *r, const uint8_t *world, int have)
{
	r->nref = 0;
	r->have_world = have;
	if (have)
		memcpy(r->world, world, 16);
	unlink(ROOM_REFS);
}

/* Correction limits: below SNAP the applied correction slews, above it jumps (a relocalization that moved the
 * world a lot; the driver hides the room meanwhile). */
#define ROOM_SLEW_M_S 0.02f
#define ROOM_SLEW_DEG_S 2.0f
#define ROOM_SNAP_M 0.25f
#define ROOM_SNAP_DEG 12.0f
/* A new reference is taken only while the room is right: the anchors in use agree with C within these. */
#define ROOM_TRUST_M 0.05f
#define ROOM_TRUST_DEG 2.0f
/* Frame jumps (room_track): a head pose this far from the previous one advanced by its velocity, 2 ms later, is the
 * engine changing its frame, or going from one of its submaps to another that does not agree with it. 5 cm and 4 degrees
 * until 2026-12-23: a room with two submaps then showed the view going back and forth between two places, for seconds, with
 * no jump counted. What a head can do by itself in the time between two samples comes on top (30 m/s2, 100 rad/s2). */
#define ROOM_JUMP_M 0.015f
#define ROOM_JUMP_DEG 1.0f
#define ROOM_HEAD_M_S2 30.0f
#define ROOM_HEAD_RAD_S2 100.0f
#define ROOM_SLIDE_M 0.02f
#define ROOM_GAP_NS 100000000LL   /* samples further apart than this are not compared */
#define ROOM_LOST_NS 1000000000LL /* position untracked this long: continuity is lost */
#define ROOM_TILT_DEG 2.0f        /* the most C may lean, for the time it takes to straighten at ROOM_SLEW_DEG_S */

/* q split as (lean) * (heading about y): the lean in degrees, and in `o` q with its lean cut to `max_deg` */
static float q_level(const float *q, float max_deg, float *o)
{
	float yaw[4] = {0, q[1], 0, q[3]}, inv[4], lean[4];
	q_norm(yaw);
	inv[0] = 0, inv[1] = -yaw[1], inv[2] = 0, inv[3] = yaw[3];
	q_mul(q, inv, lean);
	const float s = sqrtf(lean[0] * lean[0] + lean[1] * lean[1] + lean[2] * lean[2]);
	const float a = 2 * atan2f(s, fabsf(lean[3])), max = max_deg / 57.29578f;
	if (a <= max || s < 1e-7f) {
		memcpy(o, q, 4 * sizeof(float));
		return a * 57.29578f;
	}
	const float k = (lean[3] < 0 ? -1.f : 1.f) * sinf(max / 2) / s;
	for (int i = 0; i < 3; i++)
		lean[i] *= k;
	lean[3] = cosf(max / 2);
	q_mul(lean, yaw, o);
	q_norm(o);
	return a * 57.29578f;
}

/* C leaning by `max_deg` at the most, the head (at `head` in E) shown where it was. Returns 1 when C changed. */
static int c_level(struct pose7 *c, const float *head, float max_deg)
{
	float q[4], was[3], is[3];
	if (q_level(c->q, max_deg, q) <= max_deg)
		return 0;
	q_rot(c->q, head, was);
	q_rot(q, head, is);
	for (int i = 0; i < 3; i++)
		c->p[i] += was[i] - is[i];
	memcpy(c->q, q, sizeof(q));
	return 1;
}

/*
 * Every published head sample, before C is applied: absorbs the engine's frame jumps while the room is carried.
 * pos_tracked: the sample's position is tracked (Q1TRACK_POS_TRACKED). Returns 1 when a jump was absorbed.
 */
static int room_track(struct room *r, const float *q, const float *p, const float *v, const float *w, int pos_tracked,
		      int64_t now_ns)
{
	int jumped = 0;
	if (!pos_tracked) {
		if (!r->lost_ns)
			r->lost_ns = now_ns;
		if (now_ns - r->lost_ns > ROOM_LOST_NS)
			r->carry = 0;
		r->have_prev = 0;
		return 0;
	}
	r->lost_ns = 0;
	if (r->have_prev && now_ns - r->prev_ns < ROOM_GAP_NS) {
		float dt = (float)(now_ns - r->prev_ns) * 1e-9f;
		struct pose7 pred = r->prev;
		for (int i = 0; i < 3; i++)
			pred.p[i] += r->prev_v[i] * dt;
		float dp[3] = {p[0] - pred.p[0], p[1] - pred.p[1], p[2] - pred.p[2]};
		float dm = sqrtf(dp[0] * dp[0] + dp[1] * dp[1] + dp[2] * dp[2]);
		float da = q_angle_deg(q, r->prev.q) - r->prev_w * dt * 57.29578f;
		const float jm = ROOM_JUMP_M + 0.5f * ROOM_HEAD_M_S2 * dt * dt;
		const float jd = ROOM_JUMP_DEG + 0.5f * ROOM_HEAD_RAD_S2 * dt * dt * 57.29578f;
		if (r->carry && (dm > jm || da > jd)) {
			/* C' * H_new = C * H_pred: the published pose goes on as if the frame had not changed */
			struct pose7 h;
			memcpy(h.q, q, sizeof(h.q));
			memcpy(h.p, p, sizeof(h.p));
			r->c = p_mul(r->c, p_mul(pred, p_inv(h)));
			c_level(&r->c, p, ROOM_TILT_DEG);
			r->jumps++;
			r->jump_m = dm, r->jump_deg = da > 0 ? da : 0;
			jumped = 1;
			r->slow_n = 0;
		} else {
			/* the same error again and again, for 32 ms: a step the engine spread out */
			memcpy(r->slow[r->slow_at], dp, sizeof(dp));
			r->slow_at = (r->slow_at + 1) % ROOM_SLOW;
			if (r->slow_n < ROOM_SLOW)
				r->slow_n++;
			float s[3] = {0, 0, 0};
			for (int k = 0; k < r->slow_n; k++)
				for (int i = 0; i < 3; i++)
					s[i] += r->slow[k][i];
			if (r->slow_n == ROOM_SLOW && s[0] * s[0] + s[1] * s[1] + s[2] * s[2] > ROOM_SLIDE_M * ROOM_SLIDE_M) {
				r->slides++;
				r->slow_n = 0;
			}
		}
	} else {
		r->slow_n = 0;
	}
	memcpy(r->prev.q, q, sizeof(r->prev.q));
	memcpy(r->prev.p, p, sizeof(r->prev.p));
	memcpy(r->prev_v, v, sizeof(r->prev_v));
	r->prev_w = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
	r->prev_ns = now_ns;
	r->have_prev = 1;
	return jumped;
}

/*
 * One update (about 20 Hz). head = the head position in E (before the correction); tracking = map_tracking().
 * Returns 1 when the correction changed.
 */
static int room_update(struct room *r, const struct eng_state *s, const float *head, int tracking, int64_t now_ns)
{
	float dt = r->last_ns ? (float)(now_ns - r->last_ns) * 1e-9f : 0;
	r->last_ns = now_ns;
	if (dt > 1)
		dt = 1;
	r->used = 0;
	r->target = 0;
	/* C straightens whatever is known of the room: which way is down never depends on it */
	float level[4], lean = q_level(r->c.q, 180, level);
	int straightened = lean > 0.01f && c_level(&r->c, head, fmaxf(0, lean - ROOM_SLEW_DEG_S * dt));
	if (!s->ok || s->reloc) /* while the engine relocalizes its frame is about to change: keep C */
		return straightened;

	/* target: weighted blend of the per-anchor corrections C_i = T_room_anchor * inverse(T_E_anchor) */
	float qs[4] = {0, 0, 0, 0}, ps[3] = {0, 0, 0}, wsum = 0, qref[4] = {0, 0, 0, 1};
	int n = 0;
	for (int i = 0; i < AS_MAXANCH; i++) {
		if (!s->a[i].located)
			continue;
		const struct pose7 *ref = room_ref_find(r, s->a[i].uuid);
		if (!ref)
			continue;
		const struct pose7 *t_e_a = &s->a[i].odo;
		struct pose7 ci = p_mul(*ref, p_inv(*t_e_a));
		float d[3] = {t_e_a->p[0] - head[0], t_e_a->p[1] - head[1], t_e_a->p[2] - head[2]};
		float w = 1.0f / (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] + 0.25f);
		if (n == 0)
			memcpy(qref, ci.q, sizeof(qref));
		float sg = (ci.q[0] * qref[0] + ci.q[1] * qref[1] + ci.q[2] * qref[2] + ci.q[3] * qref[3]) < 0 ? -1.f : 1.f;
		for (int k = 0; k < 4; k++)
			qs[k] += w * sg * ci.q[k];
		for (int k = 0; k < 3; k++)
			ps[k] += w * ci.p[k];
		wsum += w;
		n++;
	}
	struct pose7 tgt;
	if (n) {
		memcpy(tgt.q, qs, sizeof(qs));
		q_norm(tgt.q);
		for (int k = 0; k < 3; k++)
			tgt.p[k] = ps[k] / wsum;
		c_level(&tgt, head, 0);
		r->target = 1;
	} else if (tracking) {
		tgt = p_ident(); /* no anchor located, but the saved map tracks: the room is its frame as is */
		r->target = 2;
	} else {
		return straightened; /* nothing known: C holds (and room_track carries the room through frame jumps) */
	}
	r->used = n;
	r->carry = 1;

	float dp[3] = {tgt.p[0] - r->c.p[0], tgt.p[1] - r->c.p[1], tgt.p[2] - r->c.p[2]};
	float dm = sqrtf(dp[0] * dp[0] + dp[1] * dp[1] + dp[2] * dp[2]);
	float dd = q_angle_deg(tgt.q, r->c.q);
	r->err_m = dm, r->err_deg = dd;

	/* new references: the world anchor and the listed room anchors, located without one yet, while the room is
	 * right (the anchors in use agree with C, or none has a reference yet and the saved map tracks) */
	if ((n && dm < ROOM_TRUST_M && dd < ROOM_TRUST_DEG) || (r->nref == 0 && r->target == 2)) {
		uint8_t list[ROOM_MAX + 1][16];
		int nl = uuids_read(ROOM_UUIDS, list, ROOM_MAX);
		if (r->have_world)
			memcpy(list[nl++], r->world, 16);
		int added = 0;
		for (int k = 0; k < nl && r->nref < ROOM_MAX; k++) {
			if (room_ref_find(r, list[k]))
				continue;
			for (int i = 0; i < AS_MAXANCH; i++)
				if (s->a[i].located && !memcmp(s->a[i].uuid, list[k], 16)) {
					memcpy(r->ref[r->nref].uuid, list[k], 16);
					r->ref[r->nref].t_room_anchor = p_mul(tgt, s->a[i].odo);
					r->nref++;
					added = 1;
					break;
				}
		}
		if (added)
			room_save(r);
	}

	if (dm > ROOM_SNAP_M || dd > ROOM_SNAP_DEG) {
		r->c = tgt;
		return 1;
	}
	if (dm < 1e-4f && dd < 0.01f)
		return straightened;
	float fm = dm > 0 ? fminf(1.f, ROOM_SLEW_M_S * dt / dm) : 1.f;
	float fd = dd > 0 ? fminf(1.f, ROOM_SLEW_DEG_S * dt / dd) : 1.f;
	float f = fminf(fm, fd); /* neither limit is exceeded */
	float sg = (tgt.q[0] * r->c.q[0] + tgt.q[1] * r->c.q[1] + tgt.q[2] * r->c.q[2] + tgt.q[3] * r->c.q[3]) < 0 ? -1.f : 1.f;
	for (int k = 0; k < 4; k++)
		r->c.q[k] = r->c.q[k] * (1 - f) + sg * tgt.q[k] * f;
	q_norm(r->c.q);
	for (int k = 0; k < 3; k++)
		r->c.p[k] += dp[k] * f;
	return 1;
}

/* applies the correction to a published pose (position, orientation, and the vectors in tracking space) */
static void room_apply(const struct pose7 *c, float *orient, float *pos, float *vecs[], int nvec)
{
	float t[3], q[4];
	q_rot(c->q, pos, t);
	for (int i = 0; i < 3; i++)
		pos[i] = t[i] + c->p[i];
	q_mul(c->q, orient, q);
	q_norm(q);
	memcpy(orient, q, sizeof(q));
	for (int k = 0; k < nvec; k++) {
		q_rot(c->q, vecs[k], t);
		memcpy(vecs[k], t, sizeof(t));
	}
}

/*
 * The head's pose in the room. libossdk gives its angular rates in the head's own frame, not in E as the controllers'
 * (measured 2026-11-03, quest1_hmd.c meta_push): C moves the head with its rates, which stay as they are. Until 2026-12-24 C
 * turned them too: with C turned by an angle about the vertical (a frame jump carried: 95 degrees once), that much of a
 * nod's rate went to a roll, in every prediction made with it (the warp's, SteamVR's, the PC's in a stream).
 */
static void room_apply_head(const struct pose7 *c, struct q1track_pose *p)
{
	float *v[2] = {p->linear_velocity, p->linear_acceleration};
	room_apply(c, p->orientation, p->position, v, 2);
}
