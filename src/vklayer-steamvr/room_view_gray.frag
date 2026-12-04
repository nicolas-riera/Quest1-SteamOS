#version 450
// The room view's fragment shader for our passthrough provider's frames, in place of SteamVR's
// tracked_camera_reprojection_simplified_rgb_nv12_ps (quest1_compat_modules.c, room_view_module). Same inputs, uniforms
// and output as SteamVR's (2.19.3, read from its SPIR-V): the frame's texel is Y'CbCr in an RGBA8 image (R = Cr,
// G = Y', B = Cb), turned into RGB with BT.601 full range, decoded from sRGB, times the room view's tint (or the
// tint's gradient across the view) and its opacity, premultiplied.
//
// Why (2026-12-04): with the room view on under a keyed Steam Link VR stream, vrcompositor ran at 48-60 fps worn. The
// Quest 1's cameras are gray: q1-ptprovider writes neutral chroma (128), so the three sRGB decodes of a pixel (a pow
// each) are the same one. Here a pixel with neutral chroma decodes its luma once, in half precision (as
// distort_layered_identity.frag); any other pixel (a test pattern) takes the full path. Measured (two 1500x1664 eye
// layers, tools/headset-dev/streamsim.cpp keyed at 710 MHz, the draw skipped live, two sessions each): the room view
// draw 2.15 -> 1.9 ms of GPU a frame; snapshots alike (8x8 cell means within 0.4-0.7, as two of the same shader). The
// rest of its cost is not arithmetic (the frame is a linear image written by the CPU, the layer is 2 x 2.5 MP).
precision highp float;

layout(set = 0, binding = 4, std140) uniform RoomView
{
	layout(offset = 304) vec4 tint;      // rgb: the tint, a: the opacity
	layout(offset = 352) vec2 uv_min;    // the frame's valid area
	layout(offset = 360) vec2 uv_max;
	layout(offset = 416) vec4 gradient;  // a: how much of the corner gradient replaces the tint
	layout(offset = 464) vec4 corner[4]; // the gradient's corner colours
} u;
layout(set = 0, binding = 9) uniform texture2D frame;
layout(set = 0, binding = 25) uniform sampler smp;

layout(location = 0) in vec2 uv;
layout(location = 1) in vec2 view; // the pixel's place in the view, -1..1 (the gradient)
layout(location = 0) out vec4 color;

mediump vec3 srgb_to_linear(mediump vec3 c)
{
	return mix(pow((c + 0.055) * 0.947867334, vec3(2.4)), c * 0.0773993805, lessThanEqual(c, vec3(0.04045)));
}

void main()
{
	mediump float a = u.tint.a;
	if (uv.x < u.uv_min.x || uv.x > u.uv_max.x) {
		color = vec4(0.0, 0.0, 0.0, a);
		return;
	}
	mediump vec4 t = texture(sampler2D(frame, smp), clamp(uv, u.uv_min, u.uv_max));
	mediump float cb = t.b - 0.5019, cr = t.r - 0.5019;
	mediump vec3 lin;
	if (abs(cb) + abs(cr) < 0.002) {
		mediump float y = clamp(t.g, 0.0, 1.0);
		lin = vec3(y <= 0.04045 ? y * 0.0773993805 : pow((y + 0.055) * 0.947867334, 2.4));
	} else {
		mediump vec3 rgb = vec3(t.g + 1.402 * cr, t.g - 0.344139993 * cb - 0.714139998 * cr, t.g + 1.772 * cb);
		lin = srgb_to_linear(clamp(rgb, 0.0, 1.0));
	}
	mediump vec3 tint = u.tint.rgb;
	if (u.gradient.a > 0.0) {
		mediump vec2 g = clamp(view * 0.5 + 0.5, 0.0, 1.0);
		g = g * g * g * (g * (g * 6.0 - 15.0) + 10.0);
		mediump vec3 top = mix(u.corner[0].rgb, u.corner[1].rgb, g.x);
		mediump vec3 bottom = mix(u.corner[2].rgb, u.corner[3].rgb, g.x);
		tint = mix(tint, mix(bottom, top, g.y), u.gradient.a);
	}
	color = vec4(lin * tint * a, a);
}
