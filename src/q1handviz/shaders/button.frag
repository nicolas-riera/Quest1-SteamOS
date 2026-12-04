#version 450
#extension GL_GOOGLE_include_directive : require
// The floating button as on Meta's OS: a dark translucent disc with a white mark, blue while pressed (user,
// 2026-12-04: the light opaque disc read as a white button). Marks: Menu = three bars (left hand); Oculus = Oculus's
// logo (right hand), a wide rounded ring with a thick stroke. Distances in the disc's units, edges smoothed over one
// pixel.
#include "common.glsl"

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outColor;

float RoundBox(vec2 p, vec2 b, float r)
{
	vec2 q = abs(p) - b + r;
	return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

void main()
{
	float px = max(fwidth(vUv.x), 1e-4); // one pixel, in the disc's units
	float disc = 1.0 - smoothstep(-px, px, length(vUv) - 1.0);
	if (disc < 0.5) // the button replaces the hand's pixels (q1handviz.cpp, Pipeline): a hard edge
		discard;
	float d;
	if (u.buttonFlags.x > 0.5) {
		d = abs(RoundBox(vUv, vec2(0.60, 0.37), 0.33) + 0.09) - 0.09; // outline 1.20 x 0.74, stroke 0.18
	} else {
		d = 1e9;
		for (int k = -1; k <= 1; k++)
			d = min(d, length(vec2(max(abs(vUv.x) - 0.30, 0.0), vUv.y - float(k) * 0.27)) - 0.065);
	}
	float mark = 1.0 - smoothstep(-px, px, d);
	float down = u.buttonFlags.y;
	vec3 discC = mix(vec3(0.08, 0.08, 0.09), vec3(0.10, 0.46, 0.95), down);
	float discA = mix(0.45, 0.75, down);
	outColor = vec4(Linear(mix(discC, vec3(1.0), mark)), mix(discA, 0.95, mark));
}
