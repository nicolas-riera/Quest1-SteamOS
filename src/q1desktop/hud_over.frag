#version 450
// A pixel of the performance overlay (hud_over.h): BGRA bytes, the colours times their alpha
layout(std430, set = 0, binding = 0) readonly buffer Pixels { uint px[]; };
layout(push_constant) uniform Place { ivec2 at; int w; };
layout(location = 0) out vec4 colour;
void main()
{
	const ivec2 p = ivec2(gl_FragCoord.xy) - at;
	colour = unpackUnorm4x8(px[p.y * w + p.x]).bgra;
}
