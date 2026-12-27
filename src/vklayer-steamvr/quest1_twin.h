// quest1_twin: which of SteamVR's draws are made without alpha while the PC's stream is shown (quest1_compat_pipelines.c, qd_room_pipeline).
//
// What vrcompositor draws lies in one buffer, composited over the stream: stream * (1 - alpha) + colour. Two kinds of draw must not cover the PC's
// picture with their alpha:
// - the room view, while the PC's picture has a key colour: the room goes under the stream, not over it (2026-12-03);
// - the stars of SteamVR's home, 9096 small squares drawn by its "fresnel" shader (issue #271). They are light: their colour is added to what is there,
//   and so is their alpha. At home that changes nothing, the sky under them is opaque. As a stream begins the sky fades out, its alpha from 1 to 0 in half a
//   second, and where a star adds its own the buffer covers more than around it, with little colour left: a black dot on the PC's picture for each star.
//   Without alpha they stay light alone. (By the log of each draw's shader, count and tint, 2026-12-27: no other draw of the sky adds alpha.)
#ifndef QUEST1_TWIN_H
#define QUEST1_TWIN_H

#include <stdbool.h>
#include <string.h>

enum q1_twin { Q1_TWIN_NONE, Q1_TWIN_ROOM, Q1_TWIN_STARS };

//! `name`: the file of the draw's fragment shader (SteamVR 2.19.3), or NULL
static inline enum q1_twin q1_twin_of(const char *name)
{
	if (!name)
		return Q1_TWIN_NONE;
	if (strncmp(name, "tracked_camera", 14) == 0)
		return Q1_TWIN_ROOM;
	return strncmp(name, "distort_geom_fresnel_ps", 23) == 0 ? Q1_TWIN_STARS : Q1_TWIN_NONE;
}

//! Whether the twin without alpha is drawn in its place. `keyed`: the stream has a key colour; `streaming`: there is one.
static inline bool q1_twin_drawn(enum q1_twin kind, bool keyed, bool streaming)
{
	return (kind == Q1_TWIN_ROOM && keyed) || (kind == Q1_TWIN_STARS && streaming);
}

#endif
