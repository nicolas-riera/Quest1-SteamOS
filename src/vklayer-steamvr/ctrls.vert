#version 450
// The controllers and their laser, drawn by the layer (quest1_ctrls_draw.c): SteamVR's distort_geom_vs with its matrices put together
layout(push_constant) uniform P
{
	mat4 clip;   // (rows and columns as the C code has them: multiplied from the left)
	vec4 colour;
	vec4 uv;     // the texture's part that is drawn: from xy to zw
	vec4 how;    // sRGB-encoded, the mip bias, the edges' antialiasing in pixels, flags (1 luma only, 2 opaque, 4 premultiplied, 8 alpha only, 16 fades)
	vec4 fade;   // the laser's along its length: ((v + x) * y) ^ z
	// What hides one of them (how's flag 32): `colour` is then its mesh's scale and place in y, its place in z, and its opacity; `fade` the radius
	// of the cylinder that it is bent to (0: flat), the angle of its width and the one it begins at (distort_geom_curved_vs)
} p;
layout(location = 0) in vec3 at;
layout(location = 1) in vec2 tex;
layout(location = 0) out vec2 uv;
void main()
{
	vec3 v = at;
	if ((uint(p.how.w) & 32u) != 0u && p.fade.x > 0.0) {
		const float a = tex.x * p.fade.y - p.fade.z, d = p.fade.x - p.colour.z;
		v = vec3(sin(a) * d, at.y * p.colour.x + p.colour.y, p.fade.x - cos(a) * d);
	}
	gl_Position = vec4(v, 1.0) * p.clip;
	uv = mix(p.uv.xy, p.uv.zw, tex);
}
