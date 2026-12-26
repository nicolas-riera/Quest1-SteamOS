// quest1_appcopy.h: when an app's picture goes to Monado by itself, and where in the buffer (quest1_appcopy.c).
// No Vulkan in here: test_appcopy.c checks it on the PC (tests/test_native.py).
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define Q1_APP_LEARN 8  //!< frames in a row whose picture was found, before the first one without vrcompositor's pass
#define Q1_APP_TRIES 4  //!< times it is given up for a while, before it is for good (for this app)
#define Q1_APP_EDGE 4   //!< rows around each eye that repeat its edge
#define Q1_APP_NEW_NS 1000000000ull //!< no picture for so long: the next one is another app's

//! The sizes of images and of their views, by handle: grows as needed. (2026-12-24: tables of 128 and 256 knew one picture of an app's ring
//! and not the next.)
struct q1_sizes
{
	struct
	{
		uint64_t h; //!< 0: free
		uint32_t w, ht;
	} *e;
	uint32_t cap, n; //!< cap: a power of two
};

static inline uint32_t q1_sizes_at(const struct q1_sizes *m, uint64_t h)
{
	uint32_t i = (uint32_t)((h * 0x9e3779b97f4a7c15ull) >> 32) & (m->cap - 1);
	while (m->e[i].h && m->e[i].h != h)
		i = (i + 1) & (m->cap - 1);
	return i;
}

static inline bool q1_sizes_get(const struct q1_sizes *m, uint64_t h, uint32_t *w, uint32_t *ht)
{
	if (!h || !m->cap)
		return false;
	const uint32_t i = q1_sizes_at(m, h);
	*w = m->e[i].w;
	*ht = m->e[i].ht;
	return m->e[i].h == h;
}

static inline void q1_sizes_put(struct q1_sizes *m, uint64_t h, uint32_t w, uint32_t ht)
{
	if (!h)
		return;
	if (2 * (m->n + 1) > m->cap) {
		struct q1_sizes b = {(__typeof__(m->e))calloc(m->cap ? 2 * (size_t)m->cap : 256, sizeof(m->e[0])), m->cap ? 2 * m->cap : 256, m->n};
		if (!b.e)
			return; // (not known, then)
		for (uint32_t i = 0; i < m->cap; i++)
			if (m->e[i].h)
				b.e[q1_sizes_at(&b, m->e[i].h)] = m->e[i];
		free(m->e);
		*m = b;
	}
	const uint32_t i = q1_sizes_at(m, h);
	m->n += !m->e[i].h;
	m->e[i].h = h;
	m->e[i].w = w;
	m->e[i].ht = ht;
}

static inline void q1_sizes_del(struct q1_sizes *m, uint64_t h)
{
	if (!h || !m->cap)
		return;
	uint32_t i = q1_sizes_at(m, h);
	if (!m->e[i].h)
		return;
	m->n--;
	for (uint32_t k = i;;) { // what lies after it moves up, or it would not be found any more
		m->e[i].h = 0;
		for (;;) {
			k = (k + 1) & (m->cap - 1);
			if (!m->e[k].h)
				return;
			const uint32_t at = (uint32_t)((m->e[k].h * 0x9e3779b97f4a7c15ull) >> 32) & (m->cap - 1);
			if (((k - at) & (m->cap - 1)) >= ((k - i) & (m->cap - 1)))
				break;
		}
		m->e[i] = m->e[k];
		i = k;
	}
}

//! SteamVR's own picture of one pixel, in the place of an app's that is not there yet or no more. It is copied as any other, so that the
//! frame looks as vrcompositor's would, but says nothing of the app's.
static inline bool q1_app_placeholder(uint32_t w, uint32_t h) { return w < 64 || h < 64; }

struct q1_app
{
	uint32_t w, h;     //!< an eye's picture, as the app made it
	unsigned good, bad;
	uint64_t seen_ns, hold_ns;
};

//! vrcompositor's vertex shader's choice (distort_vs_reproject_layered, 2.19.3): the app's pictures lie in a ring of three; `newest` is the
//! last one that came, taken when it was made for this very frame (`its_frame`, `frame`: vrcompositor's count of them), else the frame's `own`.
static inline uint32_t q1_app_slot(uint32_t newest, uint32_t its_frame, uint32_t frame, uint32_t own)
{
	const uint32_t s = newest < 3 && its_frame == frame ? newest : own;
	return s < 3 ? s : 2;
}

//! The layers' uniforms: which picture is the newest, then one after the other what is known of the three
#define Q1_RING_PICS_AT 16
#define Q1_RING_PIC 928

//! The same from the pass's uniforms: L the layers', B the eye's, whose floats 96 and 97 are the frame's own picture and its number
static inline uint32_t q1_app_slot_of(const uint8_t *L, const float *B)
{
	uint32_t newest, its_frame = 0, own[2];
	memcpy(&newest, L, 4);
	memcpy(own, B + 96, 8);
	if (newest < 3)
		memcpy(&its_frame, L + Q1_RING_PICS_AT + newest * Q1_RING_PIC + 8, 4);
	return q1_app_slot(newest, its_frame, own[1], own[0]);
}

//! B, a copy of the eye's uniforms, made to say that the frame's picture is the one in `slot`: whatever reads the picture's place, its pose or its
//! view asks q1_app_slot_of, so all of them are the same picture's.
static inline void q1_app_take_slot(float *B, uint32_t slot)
{
	const uint32_t own[2] = {slot, ~0u}; // (no frame's number: the newest is not taken for being made for this one)
	memcpy(B + 96, own, 8);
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

//! What vrcompositor says of an app's picture (`srgb`: its texture gives sRGB values, not linear light) made what is true of the buffer that
//! Monado gets, which always holds sRGB values. True: the copy has to encode them. For every frame, one that shows the last copy once more too:
//! until 2026-12-26 that one kept vrcompositor's word, Monado encoded the picture a second time, and a game that was late flashed white.
static inline bool q1_app_encode(uint32_t *srgb)
{
	const bool linear = *srgb == 0;
	*srgb = 1;
	return linear;
}

//! A view of the app's own texture (u0, v0, u1, v1; centre and half size) as one of the buffer.
static inline void q1_app_place(int k, uint32_t eye_h, uint32_t buf_h, float uv[4], float inside[4])
{
	const float s = (float)eye_h / (float)buf_h, o = (float)q1_app_row(k, eye_h) / (float)buf_h;
	uv[1] = o + uv[1] * s;
	uv[3] = o + uv[3] * s;
	inside[1] = o + inside[1] * s;
	inside[3] *= s;
}

//! Whether the buffers of a size that the pictures no longer have can go: `misfits` frames in a row had a picture of another size, and none that
//! Monado has or that is being made shows one of them (`in_use`). Until 2026-12-25 they went after ten seconds without use alone, and vrcompositor
//! composited meanwhile, which costs the GPU more: a rhythm game that draws its menu at 1216x1344 and its songs at 1008x1120 had that after each
//! change from one to the other, 8 times and 73 s in the two worn runs of that day. At most once a second: a game that
//! went from size to size without end would make and free 50 MB each time.
#define Q1_REFIT_FRAMES 3
#define Q1_REFIT_NS 1000000000ull
static inline bool q1_app_refit(unsigned misfits, bool in_use, uint64_t made_ns, uint64_t now)
{
	return misfits >= Q1_REFIT_FRAMES && !in_use && now - made_ns >= Q1_REFIT_NS;
}

//! What the eye gets of a game: which of its pictures vrcompositor's frames show. vrcompositor shows one at each of its own vblanks whatever the
//! game does, so its rate says nothing: the owner's "far from 72" stood beside "71.8 fps" in our logs (worn, 2026-12-25).
struct q1_app_seen
{
	uint32_t slot;
	uint8_t pose[64];     //!< the picture's, which tells two apart that lie in the same place of the ring
	uint64_t at_ns;       //!< of the first frame that showed it
	uint64_t last_ns;     //!< of the last one that did
	uint32_t shown;       //!< frames that showed it so far
	uint32_t news, again; //!< pictures, and frames that showed the one before once more
	uint32_t passed;      //!< pictures of the game's that no frame showed (its ring of three went on by two)
	uint32_t uneven;      //!< pictures that were not on show for as many frames as the one before
	uint32_t was_shown;
	uint64_t longest_ns;
};

//! A frame at `now` shows the picture in place `slot` of the ring, drawn from `pose`.
static inline void q1_app_seen(struct q1_app_seen *s, uint32_t slot, const void *pose, uint64_t now)
{
	const bool first = !s->last_ns || now - s->last_ns > Q1_APP_NEW_NS;
	s->last_ns = now;
	if (!first && slot == s->slot && !memcmp(s->pose, pose, sizeof(s->pose))) {
		s->again++;
		s->shown++;
		return;
	}
	if (!first) {
		s->news++;
		s->passed += (slot + 3 - s->slot) % 3 == 2;
		s->uneven += s->was_shown && s->was_shown != s->shown;
		s->longest_ns = now - s->at_ns > s->longest_ns ? now - s->at_ns : s->longest_ns;
		s->was_shown = s->shown;
	} else {
		s->was_shown = 0;
	}
	s->slot = slot;
	memcpy(s->pose, pose, sizeof(s->pose));
	s->at_ns = now;
	s->shown = 1;
}

//! The counts start again; what is on show stays known.
static inline void q1_app_seen_told(struct q1_app_seen *s)
{
	s->news = s->again = s->passed = s->uneven = 0;
	s->longest_ns = 0;
}
