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
// The colours are mediump (2026-12-04): the blob runs them in half precision, twice the rate and half the registers
// of float (more pixels in flight). The pass cost ~0.9 ms of GPU a frame less over the two eyes with Steam Link VR's
// stream and the dashboard (4.9 -> 4.0 ms, each measured by skipping its draw live, GPU at 710 MHz). The output is
// 8 bits: decoded from sRGB and encoded again in half precision, every 8-bit value comes back exactly as in float;
// blended under an overlay, ~10 % of pixels move by 1/255 (rounding, numpy model). The coordinates stay float (the
// inset's place and tile need more than half precision's 11 bits over a 1024-texel view).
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
layout(location = 0) out mediump vec4 color;

// Steam Link VR's sharp insets (2026-12-03). vrlink's frame is an atlas of four 1024x1024 views stacked, per eye the
// sharp inset over the wide view it sits in (quest1_views.h); vrcompositor reads the wide views only. Each inset is
// blended in here with the edge of Valve's own shader for the Frame (distort_ps_achromatic_se2): full up to 80 % of the
// inset's half size, none at 99 %. Before, the layer blended them into an output 1.5 times the frame, in a pass of its
// own with smaller levels of the copy. The layer's copy of the frame now holds each inset made smaller, at about the
// size it is shown at, in the place of its own view, which nothing else reads (quest1_modifier_record.c,
// nv12_down.frag), and this shader reads it with one tap; the places come in push constants that the layer adds to
// vrcompositor's pipeline layouts and sets as it binds this shader's pipelines (quest1_compat_pipelines.c,
// qd_push_insets). The distortion pass costs ~0.65 ms of GPU a frame more with the insets than without (2026-12-03,
// tools/headset-dev/streamsim.cpp at 710 MHz). Ways that cost more, measured: the places read from texels of the copy
// in every pixel (+2.4 ms: dependent reads), four taps a pixel over the inset's footprint instead of the tile, the
// copy's height checked in every pixel (textureSize: +0.5 ms), the tiles below the frame in a taller copy with
// vrcompositor's coordinates scaled in every pixel (+0.4 ms more: the main read then no longer straight from the
// interpolated coordinates), the copy's texture picked per read with `?:` (the blob read all three of the app's
// textures).
layout(push_constant) uniform Insets
{
	vec4 place[2]; // per atlas half (top: the left eye), the inset over the wide view: u0 v0 u1 v1 (u1 <= u0: none)
	vec4 tile[2];  // the inset made smaller, in the copy's uv
} insets;

// One function per app texture (T: app[0], app[1], app[2]), each reading only its own (not passed as a function
// argument, nor picked per read: the blob then read all three). The layer pushes places only while the stream shows
// (its picture is then the only app texture); a pixel outside the inset's place leaves at once.
#define INSET(NAME, T)                                                                                                 \
	mediump vec3 NAME(vec2 uv)                                                                                         \
	{                                                                                                                  \
		mediump vec3 c = texture(sampler2D(T, smp), uv).rgb;                                                           \
		int h = uv.y < 0.5 ? 0 : 1;                                                                                    \
		vec4 place = insets.place[h];                                                                                  \
		if (uv.x <= place.x || uv.x >= place.z || uv.y <= place.y || uv.y >= place.w)                                  \
			return c;                                                                                                  \
		vec2 f = (uv - place.xy) / (place.zw - place.xy);                                                              \
		vec2 e = abs(f * 2.0 - 1.0);                                                                                   \
		mediump float w = 1.0 - clamp((max(e.x, e.y) - 0.8) * 5.2631578, 0.0, 1.0);                                    \
		if (w <= 0.0)                                                                                                  \
			return c;                                                                                                  \
		mediump vec3 t = texture(sampler2D(T, smp), mix(insets.tile[h].xy, insets.tile[h].zw, f)).rgb;                 \
		return mix(c, t, w);                                                                                           \
	}
// layer N's bounds for this eye (2.17: column 2 = centre and half size; 2.19: column 1 = min and max, column 2 zw =
// half size) and its key colour (2.19)
#ifdef STEAMVR_2_19
#define EYE_BOUNDS(B) vec4(((B)[1].xy + (B)[1].zw) * 0.5, (B)[2].zw)
#define KEY(N) layers.layer[N].u3
#else
#define EYE_BOUNDS(B) ((B)[2])
#define KEY(N) 0u
#endif
#define BOUNDS(N) (frame.eye == 0u ? EYE_BOUNDS(layers.layer[N].eye[0].bounds) : EYE_BOUNDS(layers.layer[N].eye[1].bounds))

INSET(inset0, app[0])
INSET(inset1, app[1])
INSET(inset2, app[2])

void main()
{
	// Each layer's own uniforms are read in its case, with a constant index: indexed by `index` (a varying, which the
	// compiler does not know to be the same in every pixel) they were loaded in every pixel (2026-12-03: 0.1 ms of GPU
	// a frame over the two eyes, tools/headset-dev/streamsim.cpp at 710 MHz).
	vec2 uv = green.xy;
	mediump vec3 c;
	vec4 bounds; // the eye's bounds: centre, half size
	uint key = 0u;
	switch (index) {
	case 0u:
		c = inset0(uv);
		bounds = BOUNDS(0);
		key = KEY(0);
		break;
	case 1u:
		c = inset1(uv);
		bounds = BOUNDS(1);
		key = KEY(1);
		break;
	default:
		c = inset2(uv);
		bounds = BOUNDS(2);
		key = KEY(2);
		break;
	}
	vec2 inside = step(abs(uv - bounds.xy), bounds.zw);
	c *= inside.x * inside.y;
	if (frame.app_srgb != 0.0)
		c = mix(pow(c * 0.947867334 + 0.0521327, vec3(2.4)), c * 0.0773993805, lessThanEqual(c, vec3(0.04045)));
	mediump float a = 1.0;
	// NO_KEY: the same shader without the chroma key, which the layer binds while the stream's pictures are not keyed
	// (quest1_compat_pipelines.c, qd_plain_pipeline): the key's code alone, never run without a key, cost ~0.85 ms of
	// GPU a frame over the two eyes (2026-12-03, tools/headset-dev/streamsim.cpp at 710 MHz: fewer pixels in flight).
#if defined(STEAMVR_2_19) && !defined(NO_KEY)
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
	mediump vec4 o = texture(sampler2D(overlays, smp), green.zw);
	mediump float ao = o.a + a * (1.0 - o.a);
	mediump vec3 r =(o.rgb + c * (1.0 - o.a)) * frame.scale.xyz / max(ao, 1e-4);
#if defined(STEAMVR_2_19) && !defined(NO_KEY)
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
