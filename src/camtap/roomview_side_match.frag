#version 450
// Beside an edge, how badly the other cameras' pictures fit a pixel of this one: were it on the far surface, on the near one, or
// on something a bit farther than the near one (fingers that lean away). A finger is a vertex wide: the depth does not know it, but the
// other cameras see it where the near surface puts it, and something else where the far one would.
#extension GL_GOOGLE_include_directive : require
#include "roomview_lens.glsl"
layout(push_constant) uniform Push
{
	vec4 from;
	vec4 view;
	vec4 look; // x: the camera
} p;
layout(set = 0, binding = 0) uniform sampler2DArray cams;
layout(set = 0, binding = 1) uniform sampler2DArray verts; // a texel a vertex: inverse distance (high, low byte), root of the gray level
layout(location = 0) in vec3 ray;
layout(location = 1) in vec3 tex;
layout(location = 2) in vec2 two;
layout(location = 0) out vec4 misfit; // far, near, a bit farther than near (1 = 0.25 of the root of the gray level); this pixel's root

float Light(vec2 at, int c) { return sqrt(min(texture(cams, vec3(at, c)).r * cam[c].right.w, 1.0)); }

void main()
{
	const int me = int(p.look.x);
	const float own = Light(tex.xy, me);
	const vec3 inv = max(vec3(two.y, two.x, mix(two.y, two.x, 0.8)) * 8.0, vec3(1.0 / 30.0));
	vec3 least = vec3(1.0), sum = vec3(0.0), n = vec3(0.0);
	for (int c = 0; c < 4; c++) {
		if (c == me)
			continue;
		for (int k = 0; k < 3; k++) {
			const vec3 q = cam[me].pos.xyz - cam[c].pos.xyz + ray / inv[k], at = Raw(c, q);
			if (at.z < 4.0)
				continue;
			if (k == 0) { // behind a near thing for that camera (a desk beside an arm): it has nothing to say
				const vec2 v = texelFetch(verts, ivec3(at.xy * vec2(640.0, 480.0) / 8.0 + 0.5, c), 0).rg;
				if ((v.x * 65280.0 + v.y * 255.0) / 65535.0 * 8.0 > 1.25 / length(q) + 0.2)
					continue;
			}
			const float e = clamp(abs(Light(at.xy, c) - own) * 5.0 - 0.15, 0.0, 1.0);
			least[k] = min(least[k], e), sum[k] += e, n[k] += 1.0;
		}
	}
	// what hides the far surface from one camera need not from another: the best of them. The near one is seen by all that look there
	const vec3 mean = sum / max(n, vec3(1.0));
	misfit = vec4(n.x > 0.0 ? least.x : 0.5, n.y > 0.0 ? mean.y : 0.5, n.z > 0.0 ? mean.z : 0.5, own);
	if (n.x == 0.0 || n.y == 0.0)
		misfit.xyz = vec3(0.5);
}
