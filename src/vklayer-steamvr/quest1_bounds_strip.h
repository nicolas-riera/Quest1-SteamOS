// quest1_bounds_strip.h: how wide a quad of the play area's bounds has to be for the line SteamVR draws along its middle
// (bounds_strip.vert; test_bounds_strip.c). Read both as GLSL and as C: scalars only.
//
// SteamVR's distort_geom_hard_bounds_aa_lines_ps (2.19.3, read from its SPIR-V) discards every pixel farther from the
// middle (uv.y = 0.5) than 3.125 times uv.y's change over a pixel. So of a quad some cm wide, seen from near, only a
// band of ~6 pixels is ever drawn.
#define QBS_PX 3.7       // pixels kept on each side of the middle: 3.125, and some more
#define QBS_VIEW 512.0   // half an eye's render in pixels, less than any in use (1500x1664): wider on a larger one
#define QBS_NEAR 0.02    // the line is cut there (clip w: metres in front of the eye)

//! Half the width to draw at one end of the line, in uv.y (0.5: the whole quad). c: the middle's clip position there
//! (w > 0); a: the clip position's change over one unit of uv.y; t: the line's direction on the screen, of length 1.
float qbs_half(float cx, float cy, float cw, float ax, float ay, float aw, float tx, float ty)
{
	float dx = (ax * cw - cx * aw) / (cw * cw) * float(QBS_VIEW);
	float dy = (ay * cw - cy * aw) / (cw * cw) * float(QBS_VIEW);
	float across = abs(dx * ty - dy * tx); // pixels over one unit of uv.y, square to the line
	float k = abs(aw / cw);
	float px = float(QBS_PX);
	if (across <= 2.0 * px)
		return 0.5;
	// the pixel's size in uv.y grows away from the middle where the quad goes away from the eye: a few rounds
	float h = px / across;
	for (int i = 0; i < 4; i++)
		h = min(px * (1.0 + h * k) * (1.0 + h * k) / across, 0.5);
	return h < 0.25 ? h : 0.5; // a quad of a few pixels: drawn whole
}

//! Where the line from clip w w0 to w1 enters what is in front of the eye, 0 to 1 from the first end (w0 is behind)
float qbs_cut(float w0, float w1)
{
	return (float(QBS_NEAR) - w0) / (w1 - w0);
}
