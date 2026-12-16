#version 450
#extension GL_GOOGLE_include_directive : require
// SteamVR's lines of the play area's bounds (the walls' and the floor's), each quad narrowed to the band its fragment
// shader does not discard (quest1_bounds_strip.h). In place of distort_geom_hard_bounds_aa_lines_vs for the twin
// pipelines of quest1_bounds.c: SteamVR's vertices (position, uv) come four at a time, one quad an instance, so the
// shader knows the line; its fragment shader and its uniforms are SteamVR's own, and so is the picture.
//
// Why (2026-12-16, issue #101): the quads are wide and lie over each other near the bounds, and only a band of some
// pixels is kept of each. docs/streaming.md has the measurements.
#include "quest1_bounds_strip.h"

layout(set = 0, binding = 0, std140) uniform Draw
{
	layout(offset = 0, row_major) mat4 model;
	layout(offset = 64, row_major) mat4 view;
	layout(offset = 128, row_major) mat4 proj;
	layout(offset = 416) vec2 uv0; // the uv's ends and its rotation, as SteamVR's shader applies them
	layout(offset = 424) vec2 uv1;
	layout(offset = 500) float turn;
} u;

layout(location = 0) in vec3 p[4];
layout(location = 4) in vec2 t[4];
layout(location = 0) out vec2 uv;
layout(location = 1) out vec3 world;
layout(location = 2) out vec3 seen;

void main()
{
	// the corners as SteamVR's meshes have them (read on the headset: 46 of 46): 0 and 1 across one end of the line
	// (uv.y 0 and 1), 2 and 3 across the other; uv.x is the same at both ends of the lines without dashes
	const vec3 a0 = (p[1] - p[0]) / (t[1].y - t[0].y), a1 = (p[3] - p[2]) / (t[3].y - t[2].y); // over one unit of uv.y
	const vec3 m0 = p[0] + (0.5 - t[0].y) * a0, m1 = p[2] + (0.5 - t[2].y) * a1;                // the line's ends
	const mat4 clip = u.proj * u.view * u.model;
	const vec4 c0 = clip * vec4(m0, 1.0), c1 = clip * vec4(m1, 1.0);
	const vec4 s0 = clip * vec4(a0, 0.0), s1 = clip * vec4(a1, 0.0);
	if (c0.w < QBS_NEAR && c1.w < QBS_NEAR) { // behind the eye
		gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
		uv = vec2(0.0);
		world = seen = vec3(0.0);
		return;
	}
	// the line's part in front of the eye, then how wide it is drawn at its two ends
	const float e0 = c0.w < QBS_NEAR ? qbs_cut(c0.w, c1.w) : 0.0, e1 = c1.w < QBS_NEAR ? 1.0 - qbs_cut(c1.w, c0.w) : 1.0;
	const vec4 n0 = mix(c0, c1, e0), n1 = mix(c0, c1, e1);
	const vec2 dir = n1.xy / n1.w - n0.xy / n0.w;
	const float len = length(dir);
	const bool far = (gl_VertexIndex & 2) != 0;
	float w = 0.5;
	if (len > 1e-5 && u.turn == 0.0 && u.uv0 == vec2(0.0) && u.uv1 == vec2(1.0)) {
		const vec4 a = mix(s0, s1, e0), b = mix(s0, s1, e1);
		const float h0 = qbs_half(n0.x, n0.y, n0.w, a.x, a.y, a.w, dir.x / len, dir.y / len);
		const float h1 = qbs_half(n1.x, n1.y, n1.w, b.x, b.y, b.w, dir.x / len, dir.y / len);
		w = max(h0, h1) >= 0.5 ? 0.5 : far ? h1 : h0; // (an end drawn whole: its band would be wider than the quad)
	}
	const float e = far ? e1 : e0, y = (gl_VertexIndex & 1) != 0 ? 0.5 + w : 0.5 - w;
	const vec4 at = u.model * vec4(mix(m0, m1, e) + (y - 0.5) * mix(a0, a1, e), 1.0), eye = u.view * at;
	const vec2 q = vec2(mix(t[0].x, t[2].x, e), y);
	if (u.turn != 0.0) {
		const vec2 r = q - 0.5;
		uv = vec2(r.x * cos(u.turn) - r.y * sin(u.turn), r.x * sin(u.turn) + r.y * cos(u.turn)) + 0.5;
	} else {
		uv = mix(u.uv0, u.uv1, q);
	}
	gl_Position = u.proj * eye;
	world = at.xyz;
	seen = eye.xyz;
}
