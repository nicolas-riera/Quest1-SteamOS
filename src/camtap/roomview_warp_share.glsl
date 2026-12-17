// How much of the eye's pixel a camera takes (roomview_gpu.h).
layout(push_constant) uniform Push
{
	vec4 from;
	vec4 view;
	vec4 look; // x: the camera; y: 1 = by how well it sees, 0 = whatever is left
} p;
layout(location = 0) in vec3 at; // in the raw picture, 0..1; pixels to the edge of what the lens lights

// Its picture fades over 20 pixels, 8 from its edge and from the lens's, where it gets dark. A thing that two cameras place a bit
// apart is double in there, so it is kept narrow (40 pixels until 2026-12-17: a hand at the side was see-through).
float Share()
{
	const vec2 size = vec2(640.0, 480.0), px = at.xy * size, rim = min(px, size - px);
	return p.look.y < 0.5 ? 1.0 : clamp((min(min(rim.x, rim.y), at.z) - 8.0) / 20.0, 0.0, 1.0);
}
