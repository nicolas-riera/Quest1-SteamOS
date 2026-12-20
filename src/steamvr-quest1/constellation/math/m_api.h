// Quest1-SteamOS: the subset of Monado's math (m_api.h, m_vec3.h) the constellation tracker vendored from thaytan's
// Monado branch uses (constellation/NOTICE.md), written again here in plain C with the same conventions: quaternions
// x, y, z, w; a pose rotates then translates; math_pose_transform(a, b) is a * b. Checked against Monado's definitions
// by test_wmr_optical.cpp (TestConstellationMath).
#pragma once

#include <math.h>

#include "../xrt/xrt_defines.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define DEG_TO_RAD(d) ((d) * M_PI / 180.0)
#define RAD_TO_DEG(r) ((r) * 180.0 / M_PI)
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif
#ifndef CLAMP
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#endif
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

// --- vectors ---

static inline struct xrt_vec3
m_vec3_add(struct xrt_vec3 a, struct xrt_vec3 b)
{
	struct xrt_vec3 r = {a.x + b.x, a.y + b.y, a.z + b.z};
	return r;
}
static inline struct xrt_vec3
m_vec3_sub(struct xrt_vec3 a, struct xrt_vec3 b)
{
	struct xrt_vec3 r = {a.x - b.x, a.y - b.y, a.z - b.z};
	return r;
}
static inline struct xrt_vec3
m_vec3_mul_scalar(struct xrt_vec3 a, float s)
{
	struct xrt_vec3 r = {a.x * s, a.y * s, a.z * s};
	return r;
}
static inline struct xrt_vec3
m_vec3_inverse(struct xrt_vec3 a)
{
	struct xrt_vec3 r = {-a.x, -a.y, -a.z};
	return r;
}
static inline float
m_vec3_dot(struct xrt_vec3 a, struct xrt_vec3 b)
{
	return a.x * b.x + a.y * b.y + a.z * b.z;
}
static inline float
m_vec3_len(struct xrt_vec3 a)
{
	return sqrtf(m_vec3_dot(a, a));
}
static inline struct xrt_vec3
m_vec3_normalize(struct xrt_vec3 a)
{
	const float l = m_vec3_len(a);
	return l > 0 ? m_vec3_mul_scalar(a, 1.0f / l) : a;
}
static inline struct xrt_vec3
m_vec3_cross(struct xrt_vec3 a, struct xrt_vec3 b)
{
	struct xrt_vec3 r = {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
	return r;
}
//! in place, as Monado's
static inline void
math_vec3_normalize(struct xrt_vec3 *in)
{
	*in = m_vec3_normalize(*in);
}
//! inout += add
static inline void
math_vec3_accum(const struct xrt_vec3 *add, struct xrt_vec3 *inout)
{
	*inout = m_vec3_add(*inout, *add);
}
//! inout -= sub
static inline void
math_vec3_subtract(const struct xrt_vec3 *sub, struct xrt_vec3 *inout)
{
	*inout = m_vec3_sub(*inout, *sub);
}
static inline void
math_vec3_scalar_mul(float s, struct xrt_vec3 *inout)
{
	*inout = m_vec3_mul_scalar(*inout, s);
}

// --- quaternions ---

static inline float
math_quat_len(const struct xrt_quat *q)
{
	return sqrtf(q->x * q->x + q->y * q->y + q->z * q->z + q->w * q->w);
}
static inline void
math_quat_normalize(struct xrt_quat *q)
{
	const float l = math_quat_len(q);
	if (l > 0) {
		q->x /= l, q->y /= l, q->z /= l, q->w /= l;
	}
}
//! a * b (b first)
static inline struct xrt_quat
m_quat_mul(struct xrt_quat a, struct xrt_quat b)
{
	struct xrt_quat r = {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
	                     a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
	return r;
}
static inline struct xrt_quat
m_quat_conj(struct xrt_quat q)
{
	struct xrt_quat r = {-q.x, -q.y, -q.z, q.w};
	return r;
}
static inline void
math_quat_rotate_vec3(const struct xrt_quat *q, const struct xrt_vec3 *v, struct xrt_vec3 *out)
{
	// v + 2 w (u x v) + 2 u x (u x v), u = q's vector part
	const struct xrt_vec3 u = {q->x, q->y, q->z};
	const struct xrt_vec3 t = m_vec3_mul_scalar(m_vec3_cross(u, *v), 2.0f);
	*out = m_vec3_add(m_vec3_add(*v, m_vec3_mul_scalar(t, q->w)), m_vec3_cross(u, t));
}
//! result = left * right
static inline void
math_quat_rotate(const struct xrt_quat *left, const struct xrt_quat *right, struct xrt_quat *result)
{
	*result = m_quat_mul(*left, *right);
}
//! result = conj(left) * right: the rotation from left to right (Monado's math_quat_unrotate)
static inline void
math_quat_unrotate(const struct xrt_quat *left, const struct xrt_quat *right, struct xrt_quat *result)
{
	*result = m_quat_mul(m_quat_conj(*left), *right);
}
static inline void
math_quat_from_angle_vector(float angle, const struct xrt_vec3 *axis, struct xrt_quat *out)
{
	const float s = sinf(angle / 2);
	out->x = axis->x * s, out->y = axis->y * s, out->z = axis->z * s, out->w = cosf(angle / 2);
}
//! The quaternion's logarithm: its axis times half its angle (Monado's math_quat_ln)
static inline void
math_quat_ln(const struct xrt_quat *q, struct xrt_vec3 *out)
{
	struct xrt_quat n = *q;
	if (n.w < 0)
		n.x = -n.x, n.y = -n.y, n.z = -n.z, n.w = -n.w;
	const float s = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z);
	const float half = atan2f(s, n.w);
	const float k = s > 1e-9f ? half / s : 1.0f;
	out->x = n.x * k, out->y = n.y * k, out->z = n.z * k;
}
//! the shortest rotation taking direction a to direction b
static inline void
math_quat_from_vec_a_to_vec_b(const struct xrt_vec3 *a, const struct xrt_vec3 *b, struct xrt_quat *out)
{
	const struct xrt_vec3 an = m_vec3_normalize(*a), bn = m_vec3_normalize(*b);
	const float d = m_vec3_dot(an, bn);
	if (d < -0.999999f) { // opposite: half a turn about any perpendicular axis
		struct xrt_vec3 axis = m_vec3_cross((struct xrt_vec3){1, 0, 0}, an);
		if (m_vec3_len(axis) < 1e-6f)
			axis = m_vec3_cross((struct xrt_vec3){0, 1, 0}, an);
		axis = m_vec3_normalize(axis);
		out->x = axis.x, out->y = axis.y, out->z = axis.z, out->w = 0;
		return;
	}
	const struct xrt_vec3 c = m_vec3_cross(an, bn);
	out->x = c.x, out->y = c.y, out->z = c.z, out->w = 1 + d;
	math_quat_normalize(out);
}
//! q = swing * twist, twist about twist_axis (Monado's math_quat_decompose_swing_twist)
static inline void
math_quat_decompose_swing_twist(const struct xrt_quat *in,
                                const struct xrt_vec3 *twist_axis,
                                struct xrt_quat *swing,
                                struct xrt_quat *twist)
{
	const struct xrt_vec3 r = {in->x, in->y, in->z};
	const struct xrt_vec3 ax = m_vec3_normalize(*twist_axis);
	const struct xrt_vec3 p = m_vec3_mul_scalar(ax, m_vec3_dot(r, ax));
	struct xrt_quat t = {p.x, p.y, p.z, in->w};
	if (math_quat_len(&t) < 1e-9f) {
		t.x = t.y = t.z = 0, t.w = 1;
	} else {
		math_quat_normalize(&t);
	}
	*twist = t;
	*swing = m_quat_mul(*in, m_quat_conj(t));
}

// --- poses ---

static inline void
math_pose_transform_point(const struct xrt_pose *pose, const struct xrt_vec3 *point, struct xrt_vec3 *out)
{
	struct xrt_vec3 r;
	math_quat_rotate_vec3(&pose->orientation, point, &r);
	*out = m_vec3_add(r, pose->position);
}
//! out = a * b
static inline void
math_pose_transform(const struct xrt_pose *a, const struct xrt_pose *b, struct xrt_pose *out)
{
	struct xrt_pose r;
	math_pose_transform_point(a, &b->position, &r.position);
	r.orientation = m_quat_mul(a->orientation, b->orientation);
	math_quat_normalize(&r.orientation);
	*out = r;
}
static inline void
math_pose_invert(const struct xrt_pose *in, struct xrt_pose *out)
{
	struct xrt_pose r;
	r.orientation = m_quat_conj(in->orientation);
	const struct xrt_vec3 neg = m_vec3_inverse(in->position);
	math_quat_rotate_vec3(&r.orientation, &neg, &r.position);
	*out = r;
}
