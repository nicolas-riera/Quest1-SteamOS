#version 450
#extension GL_GOOGLE_include_directive : require
// the floating button: a square around its disc, in the quad's plane directions, drawn as a 4-vertex strip
#include "common.glsl"

layout(location = 0) out vec2 vUv; // the disc is the unit circle

void main()
{
	const vec2 corners[4] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0));
	vec2 c = corners[gl_VertexIndex] * 1.15; // room for the edge's smoothing
	vUv = c;
	gl_Position = Project(u.button.xyz + (u.ax.xyz * c.x + u.ay.xyz * c.y) * u.button.w);
}
