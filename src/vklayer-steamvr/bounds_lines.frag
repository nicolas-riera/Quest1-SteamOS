#version 450
#extension GL_EXT_control_flow_attributes : require
// SteamVR's lines of the play area's bounds (the walls' and the floor's, shown near the bounds and with the room view),
// in place of its distort_geom_hard_bounds_aa_lines_ps (quest1_compat_modules.c, module_replaced). Same inputs,
// uniforms and output as SteamVR's (2.19.3, read from its SPIR-V): an antialiased line along the middle of a wide quad,
// fading with the distance to the head and with the angle it is seen at, its ends cut, premultiplied.
//
// Why (2026-12-16, issue #101): the line is a few pixels of a quad that covers much of the view, and SteamVR's shader
// does all its work (two square roots, two powers, the quad's normal) in every pixel before it discards the ones off
// the line: 0.7 ms of GPU an eye for the bounds' largest draw (1620 indices), of the 13.9 ms of a frame, when the room
// view was on during a stream. Here a pixel off the line goes first: the line's half width is at most 3.125 times
// the width of a pixel, whatever the distance.
precision highp float;

layout(set = 0, binding = 4, std140) uniform Frame
{
	layout(offset = 64, row_major) mat4 view;
	layout(offset = 384) vec4 colour;
	layout(offset = 432) vec4 eye; // the head's position
} u;

layout(location = 0) in vec2 uv;    // x along the line, y across it: the line at 0.5
layout(location = 1) in vec3 world;
layout(location = 2) in vec3 seen;  // in the head's space
layout(location = 0) out vec4 color;

void main()
{
	const float px = length(vec2(dFdx(uv.y), dFdy(uv.y)));
	const vec3 dx = dFdx(seen), dy = dFdy(seen);
	const float off = abs(uv.y - 0.5), along = abs(fract(uv.x) - 0.5);
	[[dont_flatten]] if (off >= 3.125 * px || along >= 0.45) {
		discard;
		return;
	}
	const float far = 1.0 - pow(clamp(length(u.eye.xyz - world) * 0.5, 0.0, 1.0), 0.25);
	const float ends = clamp((0.45 - along) * 66.66667, 0.0, 1.0);
	const float in0 = px * far, out0 = px * (far + 0.125);
	float a = u.colour.a * (smoothstep(out0 + px * 2.0, out0, off) * ends);
	if (a <= 0.0)
		discard;
	const vec3 c = u.colour.rgb * (smoothstep(in0 + px * 2.0, in0, off) * ends);
	a *= pow(abs(dot(normalize((u.view * vec4(u.eye.xyz, 1.0)).xyz - seen), normalize(cross(dx, dy)))), 0.5);
	if (a <= 0.0)
		discard;
	color = vec4(c * a, a);
}
