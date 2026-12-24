#version 460
layout(push_constant) uniform P { vec4 color; vec4 place; } p; // place: scale xy, offset xy (0, 0) for a full screen
layout(location = 0) out vec4 color;
void main()
{
	vec2 v = vec2(gl_VertexIndex == 1 ? 3.0 : -1.0, gl_VertexIndex == 2 ? 3.0 : -1.0);
	gl_Position = vec4(v, p.place.x, 1.0);
	color = p.color;
}
