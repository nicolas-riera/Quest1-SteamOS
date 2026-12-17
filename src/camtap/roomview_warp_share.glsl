// How much of the eye's pixel a camera takes (roomview_gpu.h).
layout(push_constant) uniform Push
{
	vec4 from;
	vec4 view;
	vec4 look; // x: the camera; y: 1 = by how well it sees, 0 = whatever is left
} p;
layout(location = 0) in vec3 at; // in the raw picture, 0..1; pixels to the edge of what the lens lights

// Its picture fades over 40 pixels, from 4 inside its edge and the lens's. A thing that two cameras place a bit apart (the depth is never
// exact) jumps where one takes over from the other as the head turns, the more so the narrower the band: with 20 pixels the seams, two
// of which cross the middle of each eye's picture, moved more than the rest ("jelly", user, worn, 2026-12-17; with 40 as much as the
// rest, on a recording of the real cameras).
float Share()
{
	const vec2 size = vec2(640.0, 480.0), px = at.xy * size, rim = min(px, size - px);
	return p.look.y < 0.5 ? 1.0 : clamp((min(min(rim.x, rim.y), at.z) - 4.0) / 40.0, 0.0, 1.0);
}
