#version 450
// quest1_appcopy.c: an eye of an app's picture into its half of a stream buffer, and its edge's pixels a few rows further, for the filter
// that reads there (build_nv12_shaders.sh)
layout(push_constant) uniform Grow { vec2 by; } grow; // of the picture, over each of its edges
layout(location = 0) out vec2 uv;
void main()
{
	vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
	uv = p * (1.0 + 2.0 * grow.by) - grow.by;
	gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
