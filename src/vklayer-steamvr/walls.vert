#version 450
// quest1_walls_draw.c: a mesh of SteamVR's play area bounds in an app's picture (quest1_walls.h, struct q1w_push)
layout(push_constant) uniform Mesh
{
	vec4 model[3]; // to the room, from the picture's eye
	float at[9];   // from there to the picture: rows of x, y, w
	float uv[6];
	float px;
	vec4 colour;
} m;
layout(location = 0) in vec3 position;
layout(location = 1) in vec2 texcoord;
layout(location = 0) out vec2 uv;
layout(location = 1) out vec3 seen;
void main()
{
	const vec4 p = vec4(position, 1.0);
	seen = vec3(dot(m.model[0], p), dot(m.model[1], p), dot(m.model[2], p));
	uv = vec2(m.uv[0] * texcoord.x + m.uv[1] * texcoord.y + m.uv[4], m.uv[2] * texcoord.x + m.uv[3] * texcoord.y + m.uv[5]);
	const float w = dot(vec3(m.at[6], m.at[7], m.at[8]), seen);
	gl_Position = vec4(dot(vec3(m.at[0], m.at[1], m.at[2]), seen), dot(vec3(m.at[3], m.at[4], m.at[5]), seen), w - 0.05, w); // (from 5 cm on)
}
