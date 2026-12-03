#version 450
// quest1_compat.c: stands in for vrcompositor's distort_ps_layered when its distortion is an identity (Monado does the
// lens and its chromatic aberration: /etc/quest1-warp-lens "1" or "2"). That shader reads the app's eye and the
// overlays' layer three times each, once per colour channel at the channel's own distorted place, and the three
// places are the same here (driver_quest1's ComputeDistortion gives (u, v) to all three). This one reads each once
// and otherwise does what it does: the app's eye masked to its bounds, from sRGB when asked, under the overlays
// (premultiplied), scaled, to sRGB, scaled, floored; on 2.19 also the PC's chroma key (below). Same interface
// (bindings, inputs, entry point PS_DISTORT).
// Built twice (build_nv12_shaders.sh): as is for SteamVR 2.17 (the Frame's 0.3.0), and with STEAMVR_2_19 for 2.19
// (the Frame's 0.5.9), whose shader has one more vec4 before the scales and takes the eye's bounds' centre from
// row 1 (the middle of its min and max) instead of row 2.
struct EyeParams
{
	mat4 m0;
	mat4 m1;
	mat4 m2;
	mat4 m3;
	mat4 m4;
	mat4 m5;
	mat4 bounds; // 2.17: column 2 = the eye's bounds' centre and half size; 2.19: column 1 = min and max, column 2 zw =
	             // half size
};
struct Layer
{
	uint u0, u1, u2, u3, u4, u5, u6, u7;
	EyeParams eye[2];
};
layout(set = 0, binding = 4, std140) uniform Frame
{
	layout(row_major) mat4 m0;
	layout(row_major) mat4 m1;
	vec4 v2;
	vec4 v3;
#ifdef STEAMVR_2_19
	vec4 v4;
	vec4 v5;
	vec4 scale;      // before the sRGB encoding
	vec3 scale_srgb; // after it
	float f8;
	float floor_;
	float app_srgb; // the app's eye holds sRGB
	vec2 v11;
	float f12;
	float f13;
	vec2 v14;
	vec2 v15;
	vec2 v16;
	float f17;
	float f18;
	float f19;
	float f20;
	uint eye; // which of each layer's two eyes
	float f22;
	uint u23;
#else
	vec4 scale;      // before the sRGB encoding
	vec3 scale_srgb; // after it
	float f6;
	float floor_;
	float app_srgb; // the app's eye holds sRGB
	vec2 v9;
	float f10;
	float f11;
	vec2 v12;
	vec2 v13;
	vec2 v14;
	float f15;
	float f16;
	float f17;
	float f18;
	uint eye; // which of each layer's two eyes
	float f20;
	uint u21;
#endif
} frame;
layout(set = 0, binding = 6, std140) uniform Layers
{
	uint count;
	layout(row_major) Layer layer[3];
} layers;
layout(set = 0, binding = 9) uniform texture2D app[3];
layout(set = 0, binding = 25) uniform sampler smp;
layout(set = 0, binding = 13) uniform texture2D overlays;

layout(location = 0) noperspective in vec4 red;
layout(location = 1) noperspective in vec4 green; // xy: the app's eye, zw: the overlays
layout(location = 2) noperspective in vec4 blue;
layout(location = 3) flat in uint index;
layout(location = 0) out vec4 color;

void main()
{
	vec2 uv = green.xy;
	vec3 c;
	switch (index) {
	case 0u:
		c = texture(sampler2D(app[0], smp), uv).rgb;
		break;
	case 1u:
		c = texture(sampler2D(app[1], smp), uv).rgb;
		break;
	default:
		c = texture(sampler2D(app[2], smp), uv).rgb;
		break;
	}
	mat4 b = frame.eye == 0u ? layers.layer[index].eye[0].bounds : layers.layer[index].eye[1].bounds;
#ifdef STEAMVR_2_19
	vec2 centre = (b[1].xy + b[1].zw) * 0.5;
#else
	vec2 centre = b[2].xy;
#endif
	vec2 inside = step(abs(uv - centre), b[2].zw);
	c *= inside.x * inside.y;
	if (frame.app_srgb != 0.0)
		c = mix(pow(c * 0.947867334 + 0.0521327, vec3(2.4)), c * 0.0773993805, lessThanEqual(c, vec3(0.04045)));
	float a = 1.0;
#ifdef STEAMVR_2_19
	// The PC's chroma key (2026-12-02): with the room view on during a Steam Link VR stream, the PC draws a key colour
	// where the room should show (everywhere but its dashboard). vrcompositor keys it only in its shader for YCbCr
	// input (distort_ps_achromatic_se2_ck), but the layer gives it vrlink's frames as RGB, so it is keyed here with
	// the same inputs: the key colour as an index in each layer's 4th uint (0 none, 1 red, 2 green, 3 blue, 4 cyan,
	// 5 magenta, 6 yellow; 0 while the room view is off, 2 with it on, read on the headset), the noise floor and the
	// upper threshold in v4.xy (0.30 = the host's 77/255, and 0.85), an opacity floor in v4.w. Same measure as
	// se2_ck, in linear light: the key's channels less the others; transparent from the threshold down to 1.5 times
	// the noise floor; premultiplied, the key's share taken out of the colour (no green fringe). The pipeline blends
	// it over the room view (quest1_compat_pipelines.c); alpha stays 1 when no key is set.
	// 2026-12-03: the room view is in the overlays' texture here (vrcompositor's system layer), drawn without alpha
	// while the stream is keyed (quest1_compat_pipelines.c, qd_room_pipeline): its alpha is the headset's overlays'
	// alone and its colour those overlays over the room, so the keyed picture goes between the two (below).
	uint key = layers.layer[index].u3;
	bool keyed = key >= 1u && key <= 6u;
	if (keyed) {
		vec3 k3 = vec3(key == 1u || key == 5u || key == 6u, key == 2u || key == 4u || key == 6u,
		               key == 3u || key == 4u || key == 5u);
		vec3 on = mix(vec3(1.0), c, k3), off = mix(c, vec3(0.0), k3);
		float k = clamp(min(min(on.r, on.g), on.b) - max(max(off.r, off.g), off.b), 0.0, 1.0);
		float hi = frame.v4.y > 0.0 ? frame.v4.y : 0.85;
		float lo = min(1.5 * frame.v4.x, hi - 0.1);
		a = 1.0 - clamp((k - lo) / (hi - lo), 0.0, 1.0);
		a += frame.v4.w * (1.0 - a);
		c = clamp(c - (1.0 - a) * k3, vec3(0.0), vec3(a));
	}
#endif
	vec4 o = texture(sampler2D(overlays, smp), green.zw);
	float ao = o.a + a * (1.0 - o.a);
	vec3 r = (o.rgb + c * (1.0 - o.a)) * frame.scale.xyz / max(ao, 1e-4);
#ifdef STEAMVR_2_19
	// keyed: o.rgb = overlays + (1 - o.a) room; the overlays, then the picture (premultiplied), then the room. Exact
	// where the overlays are opaque or absent; at their soft edges the room is taken as o.rgb.
	if (keyed) {
		ao = 1.0;
		r = (o.rgb * (1.0 - (1.0 - o.a) * a) + c * (1.0 - o.a)) * frame.scale.xyz;
	}
#endif
	r = mix(pow(r, vec3(0.41666667)) * 1.055 - 0.055, r * 12.92, lessThanEqual(r, vec3(0.0031308)));
	color = vec4(max(r * frame.scale_srgb, vec3(frame.floor_)) * ao, ao);
}
