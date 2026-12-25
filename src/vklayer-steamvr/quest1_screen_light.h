// quest1_screen_light: how often the light that a 2D stream's big screen throws on SteamVR's surroundings is worked out again
// (quest1_screenlight.c). No Vulkan in here: test_screen_light.c checks it on the PC (tests/test_native.py).
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

//! What it is made of, in the order vrcompositor draws it, before the eyes
enum q1_light_part
{
	Q1_LIGHT_NONE = 0,     //!< not the light's
	Q1_LIGHT_SOURCE = 1,   //!< the screen's picture at 512x512, and blurred level by level down to 4x4
	Q1_LIGHT_DIFFUSE = 2,  //!< what the floor gets of it: three draws added up in one texture, so all of them or none
	Q1_LIGHT_SPECULAR = 4, //!< its reflection: six small ones
	Q1_LIGHT_ALL = 7,
};

#define Q1_LIGHT_CYCLE 6              //!< frames for all of it once: 12 times a second at 72 Hz, 17 at 104
#define Q1_LIGHT_SEEN_NS 100000000ull //!< drawn so long ago is still drawn: a frame of vrcompositor's can take that long at its worst
#define Q1_LIGHT_NEW_NS 500000000ull  //!< no light for so long: the next one is a new screen's

//! Which part a draw of `n` vertices or indices with the fragment shader `name` is of. `source`: the draw before it was the source's
static inline enum q1_light_part
q1_light_part_of(const char *name, bool source, bool indexed, uint32_t n)
{
	if (!indexed)
		return source && n == 4 ? Q1_LIGHT_SOURCE : Q1_LIGHT_NONE;
	if (!name || n != 6)
		return Q1_LIGHT_NONE;
	if (!strcmp(name, "distort_geom_simplified_ps.spv"))
		return Q1_LIGHT_SOURCE;
	if (!strcmp(name, "distort_geom_ltc_diff_ps.spv"))
		return Q1_LIGHT_DIFFUSE;
	return !strcmp(name, "distort_geom_ltc_spec_ps.spv") ? Q1_LIGHT_SPECULAR : Q1_LIGHT_NONE;
}

struct q1_light
{
	uint64_t frame_ns; //!< the last frame with a light
	uint64_t room_ns;  //!< the room view was drawn last
	uint64_t back_ns;  //!< the surroundings were
	unsigned step;
	bool whole; //!< all of it is there
};

//! A frame with a light begins at `now`: the parts of it to draw, the others stay as they are
static inline unsigned
q1_light_frame(struct q1_light *l, uint64_t now)
{
	const bool fresh = !l->frame_ns || now - l->frame_ns > Q1_LIGHT_NEW_NS;
	l->frame_ns = now;
	if (fresh)
		l->whole = false;
	// the room view in the place of the surroundings: nothing on show takes the light
	if (l->room_ns && now - l->room_ns < Q1_LIGHT_SEEN_NS && !(l->back_ns && now - l->back_ns < Q1_LIGHT_SEEN_NS)) {
		l->whole = false;
		return 0;
	}
	if (!l->whole) {
		l->whole = true;
		l->step = 0;
		return Q1_LIGHT_ALL;
	}
	l->step = (l->step + 1) % Q1_LIGHT_CYCLE;
	return l->step == 1 ? Q1_LIGHT_SOURCE : l->step == 3 ? Q1_LIGHT_DIFFUSE : l->step == 5 ? Q1_LIGHT_SPECULAR : 0;
}
