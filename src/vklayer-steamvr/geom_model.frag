#version 450
// SteamVR's distort_geom_ps (quest1_compat_modules.c puts this in its place): the texture of the controllers' models and
// of the overlays drawn as geometry, times a colour. Same inputs, uniforms and output as SteamVR's (2.19.3, read from its
// SPIR-V); only how a model's texture is read is different.
//
// Why (2026-12-16, issue #101): SteamVR gives the models a mip bias of -3.2 (the panels get -0.2, its overlayMipbias
// setting) and an anisotropic filter. A controller's 2048x2048 texture was then read eight times finer than the screen
// shows it: hardly two pixels read near each other, so memory was the cost, and the fine detail shimmers. GPU a frame for
// the bodies of two controllers at ~30 cm, both eyes: 2.24 ms as SteamVR does, 0.90 here (1.45 with only the bias put
// right). Here a model's texture is read at the detail the screen shows, with one trilinear read: the level halfway
// between the pixel's two axes, a little sharper (the panels' -0.2). docs/streaming.md has the measurements.
precision highp float;

layout(set = 0, binding = 4, std140) uniform Draw
{
	layout(offset = 384) vec4 colour;
	layout(offset = 416) vec2 uv0; // the texture's part that is drawn
	layout(offset = 424) vec2 uv1;
	layout(offset = 480) float srgb;    // the texture is sRGB-encoded
	layout(offset = 508) uint gray;     // its luma only
	layout(offset = 512) uint opaque;   // its alpha ignored
	layout(offset = 516) uint premultiplied;
	layout(offset = 520) uint mask;     // its alpha only, in the colour
	layout(offset = 528) float bias;    // the mip bias
	layout(offset = 536) float edge;    // the edges' antialiasing, in pixels (0: none)
} u;
layout(set = 0, binding = 9) uniform texture2D tex;
layout(set = 0, binding = 25) uniform sampler smp;

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;

vec4 model_texel()
{
	const vec2 size = vec2(textureSize(sampler2D(tex, smp), 0));
	const vec2 dx = dFdx(uv) * size, dy = dFdy(uv) * size;
	const float level = 0.25 * log2(max(dot(dx, dx) * dot(dy, dy), 1e-12)) - 0.2;
	return textureLod(sampler2D(tex, smp), uv, level);
}

void main()
{
	vec4 c;
	if (u.bias < -2.0) // a model's
		c = model_texel();
	else
		c = texture(sampler2D(tex, smp), uv, u.bias);
	if (u.opaque == 0u && c.a <= 0.0)
		discard;
	if (u.srgb != 0.0)
		c.rgb = mix(pow(c.rgb * 0.947867333889007568359375 + 0.0521326996386051177978515625, vec3(2.400000095367431640625)),
		            c.rgb * 0.077399380505084991455078125, lessThanEqual(c.rgb, vec3(0.040449999272823333740234375)));
	if (u.gray != 0u)
		c.rgb = vec3(dot(c.rgb, vec3(0.2125999927520751953125, 0.715200006961822509765625, 0.072200000286102294921875)));
	if (u.opaque != 0u)
		c.a = 1.0;
	c = u.mask != 0u ? u.colour * c.a : c * u.colour;
	if (u.edge > 0.0) {
		const vec2 s = sign(u.uv1 - u.uv0);
		const vec2 d = min((uv - u.uv0) * s, (u.uv1 - uv) * s) / (fwidth(uv) * u.edge);
		const float k = clamp(min(d.x, d.y), 0.0, 1.0);
		c.a *= k;
		if (u.premultiplied != 0u)
			c.rgb *= k;
	}
	color = c;
}
