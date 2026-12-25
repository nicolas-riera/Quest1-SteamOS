#version 450
#extension GL_EXT_control_flow_attributes : require
// quest1_walls_draw.c: the lines or the squares of SteamVR's play area bounds, as its own shaders draw them in 2.19.3
// (distort_geom_hard_bounds_aa_lines_ps and _aa_squares_ps, read from their SPIR-V): bands of some pixels along the middle of wide quads, or
// along the edges of squares, wider and brighter from near, fainter seen from the side. Linear light, premultiplied, into an sRGB view of the
// picture: what Monado made of vrcompositor's eye over the picture (quest1_compose_spv.h) comes out the same.
layout(constant_id = 0) const bool SQUARES = false;
layout(push_constant) uniform Mesh
{
	vec4 model[3];
	float at[9];
	float uv[6];
	float px; // pixels here to one of vrcompositor's eye
	vec4 colour;
} m;
layout(location = 0) in vec2 uv;
layout(location = 1) in vec3 seen; // from the eye
layout(location = 0) out vec4 color;

// 1 up to lo, 0 from hi
vec2 band(vec2 lo, vec2 hi, vec2 x) { return 1.0 - smoothstep(lo, hi, x); }

void main()
{
	const vec2 dx = dFdx(uv), dy = dFdy(uv);
	const vec3 across = cross(dFdx(seen), dFdy(seen));
	const vec2 size = vec2(length(vec2(dx.x, dy.x)), length(vec2(dx.y, dy.y))), px = size * m.px;
	// Most of a mesh is nothing: out before the costly part, by the widest its bands can be (near = 1, below)
	[[dont_flatten]] if (SQUARES ? all(greaterThan(0.5 - abs(uv - 0.5), 6.25 * px)) : abs(uv.y - 0.5) > 3.125 * px.y)
		discard;
	const float near = 1.0 - pow(clamp(length(seen) * 0.5, 0.0, 1.0), 0.25);
	const float facing = abs(dot(normalize(seen), normalize(across)));
	const vec2 lo = px * near, wide = px * (near + 0.125);
	float bright, alpha;
	if (SQUARES) {
		const vec2 edge = 0.5 - abs(uv - 0.5), middle = wide + 2.0 * px, off = abs(edge - middle);
		const vec2 mine = vec2(edge.x * size.y > edge.y * size.x ? 0.0 : 1.0, edge.y * size.x > edge.x * size.y ? 0.0 : 1.0);
		const vec2 b = band(lo, lo + 2.0 * px, off) * mine, a = band(wide, middle, off) * mine;
		bright = max(b.x, b.y);
		alpha = m.colour.a * max(a.x, a.y) * pow(clamp((facing - 0.2) * 2.5, 0.0, 1.0), 0.7);
	} else {
		const vec2 off = vec2(abs(uv.y - 0.5));
		const float ends = clamp((0.45 - abs(fract(uv.x) - 0.5)) * 66.66667, 0.0, 1.0);
		bright = band(lo, lo + 2.0 * px, off).y * ends;
		alpha = m.colour.a * band(wide, wide + 2.0 * px, off).y * ends * sqrt(facing);
	}
	if (!(alpha > 0.0))
		discard;
	color = vec4(m.colour.rgb * bright * alpha, alpha);
}
