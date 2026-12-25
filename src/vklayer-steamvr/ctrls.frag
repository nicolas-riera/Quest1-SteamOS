#version 450
// The controllers and their laser, drawn by the layer (quest1_ctrls_draw.c): what geom_model.frag does, which stands for SteamVR's distort_geom_ps
// in vrcompositor's own frames, with its uniforms as push constants (the reasons are there); and distort_geom_syntheticalpha_ps, the laser's.
precision highp float;
layout(push_constant) uniform P
{
	mat4 clip;
	vec4 colour;
	vec4 uv;
	vec4 how; // see ctrls.vert
	vec4 fade;
} p;
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;

void main()
{
	const uint flags = uint(p.how.w);
	if ((flags & 32u) != 0u) { // what hides one: only its depth is kept, where it is more there than not
		if (((flags & 2u) != 0u ? 1.0 : texture(tex, uv).a) * p.colour.w < 0.5)
			discard;
		color = vec4(0.0);
		return;
	}
	const vec2 dx = dFdx(uv), dy = dFdy(uv);
	vec4 c;
	if (p.how.y < -2.0) { // a model's: at the detail the picture shows
		const vec2 size = vec2(textureSize(tex, 0)), a = dx * size, b = dy * size;
		c = textureLod(tex, uv, 0.25 * log2(max(dot(a, a) * dot(b, b), 1e-12)) - 0.2);
	} else {
		c = textureGrad(tex, uv, dx * exp2(p.how.y), dy * exp2(p.how.y));
	}
	if ((flags & 2u) == 0u && c.a <= 0.0)
		discard;
	if (p.how.x != 0.0)
		c.rgb = mix(pow(c.rgb * 0.947867333889007568359375 + 0.0521326996386051177978515625, vec3(2.400000095367431640625)),
		            c.rgb * 0.077399380505084991455078125, lessThanEqual(c.rgb, vec3(0.040449999272823333740234375)));
	if ((flags & 1u) != 0u)
		c.rgb = vec3(dot(c.rgb, vec3(0.2125999927520751953125, 0.715200006961822509765625, 0.072200000286102294921875)));
	if ((flags & 2u) != 0u)
		c.a = 1.0;
	c = (flags & 8u) != 0u ? p.colour * c.a : c * p.colour;
	if (p.how.z > 0.0) {
		const vec2 s = sign(p.uv.zw - p.uv.xy), wide = (abs(dx) + abs(dy)) * p.how.z;
		const vec2 d = min((uv - p.uv.xy) * s, (p.uv.zw - uv) * s) / wide;
		const float k = clamp(min(d.x, d.y), 0.0, 1.0);
		c.a *= k;
		if ((flags & 4u) != 0u)
			c.rgb *= k;
	}
	if ((flags & 16u) != 0u)
		c *= pow(clamp((uv.y + p.fade.x) * p.fade.y, 0.0, 1.0), p.fade.z);
	color = c;
}
