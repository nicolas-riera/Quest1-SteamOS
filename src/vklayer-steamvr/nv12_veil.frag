#version 450
// quest1_modifier_copy.c: nv12_copy.frag for a picture behind SteamVR's open menu, darker by its veil (quest1_veil.h)
layout(set = 0, binding = 0) uniform sampler2D nv12;
layout(push_constant) uniform Key
{
	vec4 key, mask; // nv12_key.frag's
	vec4 veil;      // gain, off, least
} k;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
void main()
{
	const vec3 c = texture(nv12, uv).rgb;
	color = vec4(max(c * k.veil.x - k.veil.y, c * k.veil.z), 1.0);
}
