#version 450
#extension GL_GOOGLE_include_directive : require
// Meta's look: dark and translucent, a lighter grey at the silhouette (fresnel), faded toward the wrist (user,
// 2026-12-04: the light grey hands read white; Meta's OS draws them dark); the thumb and index tips glow blue while
// pinched. Only the nearest surface is drawn (depth test): a translucent shell.
#include "common.glsl"

layout(location = 0) in vec3 vPos;
layout(location = 1) in vec3 vNrm;
layout(location = 2) in vec2 vExtra;
layout(location = 0) out vec4 outColor; // straight alpha

void main()
{
	vec3 toEye = normalize(u.eyePos[pc.eye].xyz - vPos);
	float ndv = abs(dot(normalize(vNrm), toEye));
	float rim = pow(1.0 - ndv, 2.2);
	float glow = u.params.x * vExtra.y * 0.5;
	vec3 c = vec3(0.05, 0.05, 0.06) + 0.45 * rim + vec3(0.4, 0.6, 1.0) * glow;
	float a = (0.55 + 0.35 * rim + 0.3 * glow) * vExtra.x;
	outColor = vec4(Linear(min(c, vec3(1.0))), clamp(a, 0.0, 1.0));
}
