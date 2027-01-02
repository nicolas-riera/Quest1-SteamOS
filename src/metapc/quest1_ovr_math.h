// quest1_ovr_math.h: between Meta's and SteamVR's ways of saying where something is and what a picture shows. No Windows in here: test_ovr_math.c
#pragma once
#include "quest1_ovr.h"
#include <math.h>

typedef struct { float m[3][4]; } vrMatrix; // rows; the last column is the place

static ovrPosef pose_of(const vrMatrix *a)
{
	const float (*m)[4] = a->m;
	ovrPosef r;
	const float trace = m[0][0] + m[1][1] + m[2][2];
	if (trace > 0) {
		const float s = sqrtf(trace + 1) * 2;
		r.q = (ovrQuatf){(m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s, s / 4};
	} else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
		const float s = sqrtf(1 + m[0][0] - m[1][1] - m[2][2]) * 2;
		r.q = (ovrQuatf){s / 4, (m[0][1] + m[1][0]) / s, (m[0][2] + m[2][0]) / s, (m[2][1] - m[1][2]) / s};
	} else if (m[1][1] > m[2][2]) {
		const float s = sqrtf(1 + m[1][1] - m[0][0] - m[2][2]) * 2;
		r.q = (ovrQuatf){(m[0][1] + m[1][0]) / s, s / 4, (m[1][2] + m[2][1]) / s, (m[0][2] - m[2][0]) / s};
	} else {
		const float s = sqrtf(1 + m[2][2] - m[0][0] - m[1][1]) * 2;
		r.q = (ovrQuatf){(m[0][2] + m[2][0]) / s, (m[1][2] + m[2][1]) / s, s / 4, (m[1][0] - m[0][1]) / s};
	}
	r.p = (ovrVector3f){m[0][3], m[1][3], m[2][3]};
	return r;
}

static vrMatrix matrix_of(ovrPosef a)
{
	const float x = a.q.x, y = a.q.y, z = a.q.z, w = a.q.w;
	return (vrMatrix){{{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), a.p.x},
	                   {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w), a.p.y},
	                   {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y), a.p.z}}};
}

static ovrVector3f turned(ovrQuatf q, ovrVector3f v)
{
	const ovrVector3f t = {2 * (q.y * v.z - q.z * v.y), 2 * (q.z * v.x - q.x * v.z), 2 * (q.x * v.y - q.y * v.x)};
	return (ovrVector3f){v.x + q.w * t.x + q.y * t.z - q.z * t.y, v.y + q.w * t.y + q.z * t.x - q.x * t.z, v.z + q.w * t.z + q.x * t.y - q.y * t.x};
}

//! a, then b seen from a
static ovrPosef joined(ovrPosef a, ovrPosef b)
{
	const ovrQuatf p = a.q, q = b.q;
	const ovrVector3f t = turned(a.q, b.p);
	return (ovrPosef){{p.w * q.x + p.x * q.w + p.y * q.z - p.z * q.y, p.w * q.y - p.x * q.z + p.y * q.w + p.z * q.x,
	                   p.w * q.z + p.x * q.y - p.y * q.x + p.z * q.w, p.w * q.w - p.x * q.x - p.y * q.y - p.z * q.z},
	                  {a.p.x + t.x, a.p.y + t.y, a.p.z + t.z}};
}

static ovrPosef undone(ovrPosef a)
{
	const ovrQuatf q = {-a.q.x, -a.q.y, -a.q.z, a.q.w};
	const ovrVector3f t = turned(q, a.p);
	return (ovrPosef){q, {-t.x, -t.y, -t.z}};
}

//! The head a little later: it turns on by `turn` (rad/s, seen from the head) for `t` seconds and goes on by `move` (m/s, seen from where `a` is) for `way` seconds
static ovrPosef ahead(ovrPosef a, ovrVector3f turn, ovrVector3f move, float t, float way)
{
	const float w = sqrtf(turn.x * turn.x + turn.y * turn.y + turn.z * turn.z), s = w > 1e-6f ? sinf(w * t / 2) / w : t / 2;
	const ovrPosef step = {{turn.x * s, turn.y * s, turn.z * s, cosf(w * t / 2)}, {0, 0, 0}};
	ovrPosef r = joined(a, step);
	r.p = (ovrVector3f){a.p.x + move.x * way, a.p.y + move.y * way, a.p.z + move.z * way};
	return r;
}

//! How far two places are from each other: 0 for the same one
static float apart(ovrPosef a, ovrPosef b)
{
	const float s = a.q.x * b.q.x + a.q.y * b.q.y + a.q.z * b.q.z + a.q.w * b.q.w < 0 ? -1.f : 1.f;
	const float d[7] = {a.q.x - s * b.q.x, a.q.y - s * b.q.y, a.q.z - s * b.q.z, a.q.w - s * b.q.w, a.p.x - b.p.x, a.p.y - b.p.y, a.p.z - b.p.z};
	float r = 0;
	for (int i = 0; i < 7; i++)
		r += d[i] * d[i];
	return r;
}

//! What an eye sees, from SteamVR's projection for it, as its games use it. Not from GetProjectionRaw: what is called "top" there is the lower edge
//! with most headsets, and a game that takes it for the upper one draws a world that bends as the head nods (1.07 up, 1.33 down on a Quest 1).
static ovrFovPort fov_of(const float m[4][4])
{
	return (ovrFovPort){(1 + m[1][2]) / m[1][1], (1 - m[1][2]) / m[1][1], (1 - m[0][2]) / m[0][0], (1 + m[0][2]) / m[0][0]};
}

//! Which part of the texture is what the headset's eye sees: {uMin, vMin, uMax, vMax}. The game drew `drawn` into `view`; the eye sees `eye`.
//! Where the game drew less than that, the edge of its picture is the end.
static void part_of(ovrRecti view, int width, int height, ovrFovPort drawn, ovrFovPort eye, int bottom_left, float out[4])
{
	const float w = drawn.left + drawn.right, h = drawn.up + drawn.down;
	float l = w > 0 ? (drawn.left - eye.left) / w : 0, r = w > 0 ? (drawn.left + eye.right) / w : 1;
	float t = h > 0 ? (drawn.up - eye.up) / h : 0, b = h > 0 ? (drawn.up + eye.down) / h : 1;
	l = l < 0 ? 0 : l, t = t < 0 ? 0 : t, r = r > 1 ? 1 : r, b = b > 1 ? 1 : b;
	if (bottom_left) {
		const float k = t;
		t = 1 - k, b = 1 - b;
	}
	out[0] = ((float)view.x + l * (float)view.w) / (float)width, out[2] = ((float)view.x + r * (float)view.w) / (float)width;
	out[1] = ((float)view.y + t * (float)view.h) / (float)height, out[3] = ((float)view.y + b * (float)view.h) / (float)height;
}

//! A plain dead zone: 0 below `from`, then evenly up to 1
static float past(float v, float from)
{
	const float a = fabsf(v);
	return a <= from ? 0 : copysignf((a - from) / (1 - from), v);
}

// SteamVR's buttons of a Touch controller (its old way of asking) -> Meta's
enum { VR_MENU = 1, VR_GRIP = 2, VR_A = 7, VR_STICK = 32, VR_TRIGGER = 33 };
static void buttons_of(int right, uint64_t pressed, uint64_t touched, float trigger, uint32_t *buttons, uint32_t *touches)
{
	const int s = right ? 0 : 8; // X, Y and the left stick lie 8 bits above A, B and the right one
	*buttons |= (pressed >> VR_A & 1) << s | (pressed >> VR_MENU & 1) << (s + 1) | (pressed >> VR_STICK & 1) << (s + 2);
	const uint32_t thumb = (uint32_t)((touched >> VR_A & 1) | (touched >> VR_MENU & 1) << 1 | (touched >> VR_STICK & 1) << 2);
	const int index = (touched >> VR_TRIGGER & 1) || trigger > 0;
	*touches |= (thumb | (uint32_t)(index ? 0x10 : 0x20) | (thumb ? 0u : 0x40u)) << s; // on the trigger or pointing; a thumb on nothing is up
}
