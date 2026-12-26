// quest1_ctrl_pose.h: the poses that driver_quest1 gives SteamVR, for the layer in vrcompositor (src/vklayer-steamvr/quest1_ctrls.c), which draws
// the controllers and their laser itself at each of the panels' vsyncs while Steam Link VR streams: with the newest of these poses, whatever the
// rate of vrcompositor's frames (2026-12-25).
//
// Two rings in one page of shared memory. Each hand's: every pose as SteamVR got it, with its velocities, so that the layer predicts them as
// SteamVR does. The head's: the pose of each frame of vrcompositor's, by the frame's number, position and all.
//
// All in the driver's space (OpenXR's LOCAL). One writer for each ring, any reader: an entry is read, then looked at again.
// No OpenVR in here: test_ctrl_pose.c checks it on the PC. C and C++.
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define Q1_CTRL_POSE_PATH "/dev/shm/quest1-ctrl-poses"
#define Q1_CTRL_POSE_VERSION 1u
#define Q1_CTRL_RING 16
#define Q1_CTRL_FRAMES 64

struct q1_ctrl_pose
{
	int64_t at_ns;   //!< CLOCK_MONOTONIC: when the hand was, or is meant to be, there
	uint32_t valid;  //!< the layer may draw it (q1_ctrl_drawable)
	float q[4];      //!< w, x, y, z (DriverPose_t::qRotation)
	float pos[3], vel[3]; //!< m, m/s
	float ang[3];    //!< rad/s, in the frame of q
	float dq[4], dt[3]; //!< DriverPose_t::qDriverFromHeadRotation, vecDriverFromHeadTranslation: from there to SteamVR's raw pose
};

struct q1_frame_pose
{
	uint64_t frame;
	int64_t at_ns; //!< the time it was predicted for
	float q[4], pos[3];
};

struct q1_ctrl_entry
{
	uint32_t seq; //!< odd while it is written
	struct q1_ctrl_pose p;
};

struct q1_frame_entry
{
	uint32_t seq;
	struct q1_frame_pose p;
};

struct q1_ctrl_poses
{
	uint32_t version;
	uint32_t n[2];      //!< poses written so far, a hand each (0 left)
	int64_t reader_ns;  //!< the layer: when it looked last,
	int64_t next_ns;    //!< ... and when it will look next: the driver has a new pose ready just before
	uint64_t newest;    //!< the head's last entry: the frame that vrcompositor renders now
	struct q1_ctrl_entry hand[2][Q1_CTRL_RING];
	struct q1_frame_entry head[Q1_CTRL_FRAMES];
};

#define Q1_SEQ_WRITE(e, value) \
	do { \
		const uint32_t s_ = __atomic_load_n(&(e)->seq, __ATOMIC_RELAXED) | 1u; \
		__atomic_store_n(&(e)->seq, s_, __ATOMIC_RELAXED); \
		__atomic_thread_fence(__ATOMIC_RELEASE); \
		(e)->p = *(value); \
		__atomic_store_n(&(e)->seq, s_ + 1u, __ATOMIC_RELEASE); \
	} while (0)
#define Q1_SEQ_READ(e, out, ok) \
	do { \
		const uint32_t s_ = __atomic_load_n(&(e)->seq, __ATOMIC_ACQUIRE); \
		*(out) = (e)->p; \
		__atomic_thread_fence(__ATOMIC_ACQUIRE); \
		(ok) = s_ != 0 && !(s_ & 1u) && __atomic_load_n(&(e)->seq, __ATOMIC_RELAXED) == s_; \
	} while (0)

//! May the layer draw what this device shows? Not a tracked hand's laser: it has no place in the hand, as its ray comes from the shoulder
//! (controllers_update.cpp). Drawn as a controller's, at a place kept from an earlier frame, it stayed behind and jumped (worn, 2026-12-26)
static inline bool q1_ctrl_drawable(bool pose_valid, bool connected, bool on_hand) { return pose_valid && connected && !on_hand; }

static inline void q1_ctrl_put(struct q1_ctrl_poses *t, int hand, const struct q1_ctrl_pose *p)
{
	const uint32_t n = __atomic_load_n(&t->n[hand], __ATOMIC_RELAXED);
	struct q1_ctrl_entry *e = &t->hand[hand][n % Q1_CTRL_RING];
	Q1_SEQ_WRITE(e, p);
	__atomic_store_n(&t->n[hand], n + 1u, __ATOMIC_RELEASE);
}

//! The hand's newest pose, or the one `back` before it. False: none, or it is being written over
static inline bool q1_ctrl_get(const struct q1_ctrl_poses *t, int hand, uint32_t back, struct q1_ctrl_pose *out)
{
	const uint32_t n = __atomic_load_n(&t->n[hand], __ATOMIC_ACQUIRE);
	if (n <= back || back >= Q1_CTRL_RING - 1)
		return false;
	bool ok;
	const struct q1_ctrl_entry *e = &t->hand[hand][(n - 1u - back) % Q1_CTRL_RING];
	Q1_SEQ_READ(e, out, ok);
	return ok;
}

static inline void q1_frame_put(struct q1_ctrl_poses *t, const struct q1_frame_pose *p)
{
	struct q1_frame_entry *e = &t->head[p->frame % Q1_CTRL_FRAMES];
	Q1_SEQ_WRITE(e, p);
	__atomic_store_n(&t->newest, p->frame, __ATOMIC_RELEASE);
}

static inline bool q1_frame_get(const struct q1_ctrl_poses *t, uint64_t frame, struct q1_frame_pose *out)
{
	bool ok;
	const struct q1_frame_entry *e = &t->head[frame % Q1_CTRL_FRAMES];
	Q1_SEQ_READ(e, out, ok);
	return ok && out->frame == frame;
}

//! w, x, y, z: r = a * b
static inline void q1_ctrl_mul(const float a[4], const float b[4], float r[4])
{
	const float t[4] = {a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3], a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
	                    a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1], a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0]};
	memcpy(r, t, sizeof(t));
}

//! A pose (w, x, y, z; position) as 3x4, row-major, for column vectors
static inline void q1_ctrl_mat(const float q[4], const float p[3], float m[12])
{
	const float n = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3], s = n > 1e-12f ? 2.0f / n : 0.0f;
	const float w = q[0], x = q[1], y = q[2], z = q[3];
	const float t[12] = {1 - s * (y * y + z * z), s * (x * y - z * w), s * (x * z + y * w), p[0], s * (x * y + z * w), 1 - s * (x * x + z * z),
	                     s * (y * z - x * w), p[1], s * (x * z - y * w), s * (y * z + x * w), 1 - s * (x * x + y * y), p[2]};
	memcpy(m, t, sizeof(t));
}

#define Q1_CTRL_AHEAD_S 0.1f //!< no further than this from the pose's own time

//! Where q and pos are at `when`, by the velocities
static inline void q1_ctrl_ahead(const struct q1_ctrl_pose *p, int64_t when, float q[4], float pos[3])
{
	float dt = (float)(when - p->at_ns) * 1e-9f;
	dt = dt < 0 ? 0 : dt > Q1_CTRL_AHEAD_S ? Q1_CTRL_AHEAD_S : dt;
	const float rate = sqrtf(p->ang[0] * p->ang[0] + p->ang[1] * p->ang[1] + p->ang[2] * p->ang[2]), half = 0.5f * rate * dt;
	const float k = rate > 1e-6f ? sinf(half) / rate : 0.0f;
	const float turn[4] = {cosf(half), p->ang[0] * k, p->ang[1] * k, p->ang[2] * k};
	q1_ctrl_mul(p->q, turn, q);
	for (int i = 0; i < 3; i++)
		pos[i] = p->pos[i] + p->vel[i] * dt;
}

//! Where SteamVR has the hand at `when`: predicted, then its raw pose from there (3x4)
static inline void q1_ctrl_at(const struct q1_ctrl_pose *p, int64_t when, float m[12])
{
	float q[4], at[3], a[12];
	q1_ctrl_ahead(p, when, q, at);
	q1_ctrl_mat(q, at, a);
	float r[4], t[3];
	q1_ctrl_mul(q, p->dq, r);
	for (int i = 0; i < 3; i++)
		t[i] = a[4 * i] * p->dt[0] + a[4 * i + 1] * p->dt[1] + a[4 * i + 2] * p->dt[2] + a[4 * i + 3];
	q1_ctrl_mat(r, t, m);
}

//! When the driver's next pose is due: just before the layer looks, `per` after the last at the latest (ns). The driver's own rate when nobody does
#define Q1_CTRL_BEFORE_NS 1200000
static inline int64_t q1_ctrl_next(const struct q1_ctrl_poses *t, int64_t now, int64_t per)
{
	const int64_t seen = t ? __atomic_load_n(&t->reader_ns, __ATOMIC_RELAXED) : 0, next = t ? __atomic_load_n(&t->next_ns, __ATOMIC_RELAXED) : 0;
	if (seen <= 0 || now - seen > 100000000 || next <= seen || next - seen > 20000000)
		return now + per;
	const int64_t step = next - seen;
	int64_t at = next - Q1_CTRL_BEFORE_NS;
	while (at < now + 1000000) // (that one is served, or too near)
		at += step;
	return at;
}
