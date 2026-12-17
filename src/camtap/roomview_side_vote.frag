#version 450
// Which of a camera's two surfaces a pixel of its picture belongs to, beside an edge (camera_layers.h): 0 the far one .. 1 the
// near one. Two things say it, both the more the closer they are and the more their gray is like the pixel's:
// - the depth, which only knows it every 8 pixels and to a vertex or so: the vertices around vote for the surface that their
//   distance is nearer to;
// - the other cameras' pictures, pixel by pixel (roomview_side_match.frag).
layout(push_constant) uniform Push
{
	vec4 from;
	vec4 view;
	vec4 look; // x: the camera
} p;
layout(set = 0, binding = 1) uniform sampler2DArray verts;  // a texel a vertex: inverse distance (high, low byte), root of the gray level
layout(set = 0, binding = 3) uniform sampler2DArray misfits;
layout(location = 0) in vec3 ray;
layout(location = 1) in vec3 tex;
layout(location = 2) in vec2 two;
layout(location = 0) out vec4 side; // .., 1 (drawn)

void main()
{
	const int me = int(p.look.x);
	const ivec2 here = ivec2(gl_FragCoord.xy);
	const ivec2 most = textureSize(misfits, 0).xy - 1;
	const float gray = texelFetch(misfits, ivec3(here, me), 0).a;
	vec4 sum = vec4(0.0);
	for (int y = -3; y <= 3; y++)
		for (int x = -3; x <= 3; x++) {
			const vec4 m = texelFetch(misfits, ivec3(clamp(here + ivec2(x, y), ivec2(0), most), me), 0);
			const float unlike = (m.a - gray) / 0.08, w = (1.0 - float(x * x + y * y) / 24.0) * exp(-unlike * unlike) * step(0.002, m.a);
			sum += vec4(m.rgb, 1.0) * w;
		}
	const vec3 fit = sum.rgb / max(sum.a, 1e-3);
	// only where one of the two really fits and the other does not, and only for things within reach (full at 0.57 m, none from 0.73 m):
	// hands are what is thinner than the depth's grid. (On real cameras it put pieces of a lamp, of the wall and of a laptop where
	// they are not, 2026-12-17, the same 40 pictures with and without: what they show there had another distance than both)
	const float near = min(fit.y, fit.z), reach = smoothstep(0.17, 0.22, two.x);
	const float seen = reach * (max(0.0, fit.x - near - 0.3) * clamp(1.5 - 8.0 * near, 0.0, 1.0) - max(0.0, near - fit.x - 0.3) * clamp(1.5 - 8.0 * fit.x, 0.0, 1.0));

	const vec2 cell = tex.xy * vec2(640.0, 480.0) / 8.0;
	const ivec2 base = ivec2(floor(cell)), last = textureSize(verts, 0).xy - 1;
	const float mid = 0.5 * (two.x + two.y), per = 2.0 / max(two.x - two.y, 1e-4);
	float votes = 0.0, all = 1e-6;
	for (int y = -2; y <= 3; y++)
		for (int x = -2; x <= 3; x++) {
			const ivec2 v = base + ivec2(x, y);
			const vec2 off = vec2(v) - cell;
			const float close = max(0.0, 1.0 - dot(off, off) / 9.0);
			const vec3 t = texelFetch(verts, ivec3(clamp(v, ivec2(0), last), me), 0).rgb;
			const float inv = (t.r * 65280.0 + t.g * 255.0) / 65535.0, unlike = (t.b - gray) / 0.05;
			const float w = close * close * (0.03 + exp(-unlike * unlike));
			votes += w * clamp((inv - mid) * per, -1.0, 1.0), all += w;
		}
	// (where nothing tells them apart, the near one: a whole arm with a bit of wall on it looks right, one with holes does not)
	side = vec4(0.5 + 0.5 * clamp(votes / all + 3.0 * seen + 0.1, -1.0, 1.0), 0.0, 0.0, 1.0);
}
