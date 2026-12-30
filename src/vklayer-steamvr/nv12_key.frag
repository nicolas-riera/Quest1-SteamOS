#version 450
#extension GL_EXT_control_flow_attributes : require
// quest1_modifier.c: nv12_copy.frag for a keyed picture (the room view on), with the PC's key colour taken out here: the result is
// premultiplied, sRGB-encoded, its alpha how much of the picture is left, and Monado lays it over the room view as it is.
//
// Why (2026-12-24): taken out in Monado's warp, for every pixel of the panels at every refresh, the key cost 1.2 ms of the 9.6 a frame has at
// 104 Hz. Here it is once a picture, a texel each. The rule is SteamVR's (distort_layered_identity.frag): in linear light, by how much
// the key's channels are above the others, transparent up to `key.x`, opaque from `key.y`, never below `key.z`.
layout(set = 0, binding = 0) uniform sampler2D nv12;
layout(push_constant) uniform Key
{
	vec4 key;  // from the most: opaque under x, gone over y; z: the floor of the opacity; w: 1, the picture holds sRGB values
	vec4 mask; // xyz: 1 for the key colour's channels
	vec4 veil; // SteamVR's behind its menu: gain, off, least (quest1_veil.h; 1, 0, 1: none)
} k;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
mediump vec3 dec(mediump vec3 c)
{
	return mix(pow(c * 0.947867334 + 0.0521327, vec3(2.4)), c * 0.0773993805, lessThanEqual(c, vec3(0.04045)));
}
mediump vec3 enc(mediump vec3 r)
{
	return mix(pow(r, vec3(0.41666667)) * 1.055 - 0.055, r * 12.92, lessThanEqual(r, vec3(0.0031308)));
}
// c (premultiplied by a) behind SteamVR's menu
mediump vec4 veiled(mediump vec3 c, float a)
{
	return vec4(max(c * k.veil.x - k.veil.y * a, c * k.veil.z), a);
}
void main()
{
	mediump vec3 c = texture(nv12, uv).rgb;
	const mediump vec3 on = mix(vec3(1.0), c, k.mask.rgb), off = mix(c, vec3(0.0), k.mask.rgb);
	mediump vec3 oo = vec3(min(min(on.r, on.g), on.b), max(max(off.r, off.g), off.b), 0.0);
	[[branch]] if (oo.x <= oo.y) { // no key at all
		color = veiled(c, 1.0);
		return;
	}
	const bool srgb = k.key.w > 0.5;
	if (srgb)
		oo = dec(oo);
	float a = 1.0 - clamp((clamp(oo.x - oo.y, 0.0, 1.0) - k.key.x) / (k.key.y - k.key.x), 0.0, 1.0);
	a += k.key.z * (1.0 - a);
	// Nearly every texel is all key or none of it: without the powers for those
	[[branch]] if (a <= 0.0) {
		color = vec4(0.0);
		return;
	}
	[[branch]] if (a >= 1.0) {
		color = veiled(c, 1.0);
		return;
	}
	mediump vec3 l = srgb ? dec(c) : c;
	l = clamp(l - (1.0 - a) * k.mask.rgb, vec3(0.0), vec3(a));
	color = veiled(srgb ? enc(l) : l, a);
}
