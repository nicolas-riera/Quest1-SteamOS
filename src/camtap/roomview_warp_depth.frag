#version 450
// The depth pass of roomview_gpu.h: a fragment that is never discarded, though the driver can't know. The Adreno 540 sorts a
// render pass's triangles into tiles first, makes a coarse depth of all of them, and drops what is behind it: the cameras
// drawn first, as the ones after are nearer (a slice of the depth range each), though nothing covers them. With a discard
// here it does not trust that coarse depth (2026-12-17; test_roomview_gpu, "each camera's share"). It needs a fragment shader
// anyway: a pipeline of a vertex shader alone with push constants reads outside any memory ("GPU PAGE FAULT" in dmesg).
layout(push_constant) uniform Push
{
	vec4 from;
	vec4 view;
	vec4 look; // z: 0
} p;
void main()
{
	if (p.look.z > 0.5)
		discard;
}
