// quest1_appcopy.h: when an app's picture goes to Monado by itself, and where in the buffer (quest1_appcopy.c).
// No Vulkan in here: test_appcopy.c checks it on the PC (tests/test_native.py).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define Q1_APP_LEARN 8  //!< frames in a row whose picture was found, before the first one without vrcompositor's pass
#define Q1_APP_TRIES 4  //!< times it is given up for a while, before it is for good (for this app)
#define Q1_APP_EDGE 4   //!< rows around each eye that repeat its edge
#define Q1_APP_NEW_NS 1000000000ull //!< no picture for so long: the next one is another app's

struct q1_app
{
	uint32_t w, h;     //!< an eye's picture, as the app made it
	unsigned good, bad;
	uint64_t seen_ns, hold_ns;
};

//! vrcompositor's vertex shader's choice (distort_vs_reproject_layered, 2.19.3): the app's pictures lie in a ring of three; `newest` is the
//! last one that came, taken when it is of this pass' eye (`its_eye`, `eye`), else the one the frame was made for (`own`).
static inline uint32_t q1_app_slot(uint32_t newest, uint32_t its_eye, uint32_t eye, uint32_t own)
{
	const uint32_t s = newest < 3 && its_eye == eye ? newest : own;
	return s < 3 ? s : 2;
}

//! A frame that vrcompositor drew itself: whether both eyes' pictures were found, and their size.
static inline void q1_app_look(struct q1_app *a, bool found, uint32_t w, uint32_t h, uint64_t now)
{
	if (now - a->seen_ns > Q1_APP_NEW_NS) {
		a->good = a->bad = 0;
		a->hold_ns = 0;
	}
	a->seen_ns = now;
	if (!found || w != a->w || h != a->h)
		a->good = 0;
	if (!found)
		return;
	a->w = w;
	a->h = h;
	if (a->good < Q1_APP_LEARN)
		a->good++;
}

static inline bool q1_app_ready(const struct q1_app *a, uint64_t now)
{
	return a->good >= Q1_APP_LEARN && a->bad < Q1_APP_TRIES && now >= a->hold_ns && now - a->seen_ns < Q1_APP_NEW_NS;
}

//! A frame's pictures were given to Monado. False: they have another size now, the next ones go the old way until they are known again.
static inline bool q1_app_given(struct q1_app *a, uint32_t w, uint32_t h, uint64_t now)
{
	a->seen_ns = now;
	if (w == a->w && h == a->h)
		return true;
	a->good = 0;
	return false;
}

//! A frame without its picture: vrcompositor draws the next ones, for a second, then two, then four.
static inline void q1_app_failed(struct q1_app *a, uint64_t now)
{
	a->hold_ns = now + (1000000000ull << (a->bad < 8 ? a->bad : 8));
	a->bad++;
	a->good = 0;
}

//! The size of an eye in the buffer: the picture's own, at most what vrcompositor would have drawn it at; and the buffer's.
static inline void q1_app_size(uint32_t w, uint32_t h, uint32_t max_w, uint32_t max_h, uint32_t eye[2], uint32_t buf[2])
{
	eye[0] = w < max_w ? w : max_w;
	eye[1] = h < max_h ? h : max_h;
	buf[0] = eye[0];
	buf[1] = 2 * (eye[1] + 2 * Q1_APP_EDGE);
}

//! The first row of eye k in the buffer.
static inline uint32_t q1_app_row(int k, uint32_t eye_h) { return Q1_APP_EDGE + (uint32_t)k * (eye_h + 2 * Q1_APP_EDGE); }

//! A view of the app's own texture (u0, v0, u1, v1; centre and half size) as one of the buffer.
static inline void q1_app_place(int k, uint32_t eye_h, uint32_t buf_h, float uv[4], float inside[4])
{
	const float s = (float)eye_h / (float)buf_h, o = (float)q1_app_row(k, eye_h) / (float)buf_h;
	uv[1] = o + uv[1] * s;
	uv[3] = o + uv[3] * s;
	inside[1] = o + inside[1] * s;
	inside[3] *= s;
}
