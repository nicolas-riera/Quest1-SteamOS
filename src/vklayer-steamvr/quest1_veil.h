// quest1_veil.h: SteamVR's veil, by which the picture behind its menu is darker while the menu is open (issue #193).
//
// SteamVR makes it with the colour it clears an eye's overlays to: black, with an alpha of about a half and no draw. Over a picture that
// Monado reads itself our eyes are cleared in parts, to nothing (quest1_eyerect.c), so the veil was gone. It goes into the picture instead, as
// it is copied: a few operations there, none in the warp, and the same for a stream, a keyed one and a Quest game.
// No Vulkan in here: test_veil.c checks it on the PC (tests/test_native.py).
#pragma once
#include <math.h>
#include <stdatomic.h>
#include <stdint.h>

//! A veil that no eye has asked for again in this long is over: vrcompositor draws no eye once nothing of its own shows. (Its slowest frames, the
//! menu over the room view, are 0.2 s apart.)
#define Q1_VEIL_NS 500000000ull

struct q1_veil
{
	_Atomic uint32_t alpha; //!< in 1/65535, the last eye's
	_Atomic uint64_t ns;    //!< ... and when it began
};

//! An eye that lies over a picture begins, cleared to black of `alpha` if it was up to SteamVR (0: no veil)
static inline void q1_veil_asked(struct q1_veil *v, float alpha, uint64_t now)
{
	atomic_store(&v->alpha, alpha > 0 ? (uint32_t)((alpha < 1 ? alpha : 1) * 65535.0f + 0.5f) : 0);
	atomic_store(&v->ns, now);
}

//! How a picture's sRGB values c are darkened: max(c * gain - off, c * least), the shaders' `veil`. Without a veil: 1, 0, 1, which is c
struct q1_veil_by
{
	float gain, off, least;
};

//! Monado lays an eye over the picture in linear light, where the veil leaves l = 1 - alpha of it. The sRGB curve is (c + 0.055) / 1.055 to the
//! power of 2.4 but at its dark end, so l times as much light is a line in c: SteamVR's 0.58 to a third of a step of 255. (One multiplication alone left the dark tones up to
//! 4 steps too light.)
static inline struct q1_veil_by q1_veil_by(const struct q1_veil *v, uint64_t now)
{
	const uint32_t a = atomic_load(&v->alpha);
	if (a == 0 || now > atomic_load(&v->ns) + Q1_VEIL_NS)
		return (struct q1_veil_by){1, 0, 1};
	const float l = 1.0f - (float)a / 65535.0f, g = powf(l, 1.0f / 2.4f);
	return (struct q1_veil_by){g, 0.055f * (1.0f - g), l};
}
