// test_twin: what is drawn without alpha over the PC's stream (quest1_twin.h), and that a star leaves no black dot on it as SteamVR's sky fades out.
#include "quest1_twin.h"

#include <stdio.h>

static int bad;
#define CHECK(x) ((x) ? 0 : (bad++, printf("line %d: %s\n", __LINE__, #x)))

//! One pixel of the eye over the stream: the sky (blended: source alpha, one minus it; its alpha: one, one minus it), then a star on it (added, one and one,
//! its alpha too unless it is the twin), then the frame's buffer over the stream
static float shown(float stream, float sky, float fade, float star, bool twin)
{
	float c = sky * fade, a = fade;
	c += star * fade;
	if (!twin)
		a = a + star * fade > 1 ? 1 : a + star * fade;
	return stream * (1 - a) + c;
}

int main(void)
{
	CHECK(q1_twin_of("tracked_camera_reprojection_ps.spv") == Q1_TWIN_ROOM);
	CHECK(q1_twin_of("distort_geom_fresnel_ps.spv") == Q1_TWIN_STARS);
	CHECK(q1_twin_of("distort_geom_ps.spv") == Q1_TWIN_NONE && q1_twin_of("distort_geom_aurora_sky_ps.spv") == Q1_TWIN_NONE);
	CHECK(q1_twin_of(NULL) == Q1_TWIN_NONE);

	// the room view: with the key alone, as before
	CHECK(q1_twin_drawn(Q1_TWIN_ROOM, true, true) && !q1_twin_drawn(Q1_TWIN_ROOM, false, true) && !q1_twin_drawn(Q1_TWIN_ROOM, false, false));
	// the stars: over a stream's or a game's picture; at home as SteamVR draws them
	CHECK(q1_twin_drawn(Q1_TWIN_STARS, false, true) && q1_twin_drawn(Q1_TWIN_STARS, true, true) && !q1_twin_drawn(Q1_TWIN_STARS, false, false));
	CHECK(!q1_twin_drawn(Q1_TWIN_NONE, true, true));

	// where a star is, the picture is never darker than beside it
	const bool twin = q1_twin_drawn(q1_twin_of("distort_geom_fresnel_ps.spv"), false, true);
	int dots = 0;
	for (int f = 0; f <= 20; f++)
		for (float star = 0.1f; star <= 0.5f; star += 0.1f) {
			const float fade = 1 - f / 20.f, beside = shown(1.5f, 0.2f, fade, 0, false);
			CHECK(shown(1.5f, 0.2f, fade, star, twin) >= beside - 1e-6f);
			dots += shown(1.5f, 0.2f, fade, star, false) < beside * 0.95f;
		}
	CHECK(dots > 10); // (what it was)
	printf(bad ? "%d wrong\n" : "ok\n", bad);
	return bad != 0;
}
