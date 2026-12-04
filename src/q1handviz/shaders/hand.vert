#version 450
#extension GL_GOOGLE_include_directive : require
// Meta's hand mesh, skinned with up to four bones a vertex (linear blend, as Meta's runtime does)
#include "common.glsl"

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNrm;
layout(location = 2) in vec4 inBone;   // bone indices, as floats
layout(location = 3) in vec4 inWeight;
layout(location = 4) in vec2 inExtra;  // x: fade toward the forearm, y: thumb / index tip (pinch glow)

layout(location = 0) out vec3 vPos;
layout(location = 1) out vec3 vNrm;
layout(location = 2) out vec2 vExtra;

void main()
{
	vec4 r0 = vec4(0.0), r1 = vec4(0.0), r2 = vec4(0.0);
	for (int k = 0; k < 4; k++) {
		int b = int(inBone[k] + 0.5) * 3;
		float w = inWeight[k];
		r0 += w * u.skin[b];
		r1 += w * u.skin[b + 1];
		r2 += w * u.skin[b + 2];
	}
	vec4 p4 = vec4(inPos, 1.0);
	vPos = vec3(dot(r0, p4), dot(r1, p4), dot(r2, p4));
	vNrm = vec3(dot(r0.xyz, inNrm), dot(r1.xyz, inNrm), dot(r2.xyz, inNrm));
	vExtra = inExtra;
	gl_Position = Project(vPos);
	if (u.params.w < 0.5) // the hand not shown (only the button): every triangle off the picture
		gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
}
