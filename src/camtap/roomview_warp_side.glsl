// Which of a camera's two surfaces a pixel of its picture belongs to, beside an edge (camera_layers.h): 0 the far one .. 1 the
// near one. The depth only knows it every 8 pixels and to a vertex or so. So the vertices around vote, each for the
// surface that its distance is nearer to, and the more the closer it is and the more its gray is like the pixel's. Where
// the two surfaces look the same, what is left is the vertices' places alone, as a smooth line.
layout(push_constant) uniform Push
{
	vec4 from;
	vec4 view;
	vec4 look; // x: the camera; y: 1 = by how well it sees, 0 = whatever is left; z: the surface (roomview_warp.vert)
} p;
layout(set = 0, binding = 0) uniform sampler2DArray cams;
layout(set = 0, binding = 1) uniform sampler2DArray verts; // a texel a vertex: inverse distance (high, low byte), root of the gray level
layout(location = 0) in vec3 at; // in the raw picture, 0..1; pixels to the edge of what the lens lights
layout(location = 1) in vec3 two;

const vec2 kSize = vec2(640.0, 480.0);
const float kStep = 8.0;

float Near()
{
	const vec2 tex = at.xy, d = 0.8 / kSize;
	const float gray = sqrt(0.25 * (texture(cams, vec3(tex + d, p.look.x)).r + texture(cams, vec3(tex - d, p.look.x)).r +
	                                texture(cams, vec3(tex.x + d.x, tex.y - d.y, p.look.x)).r + texture(cams, vec3(tex.x - d.x, tex.y + d.y, p.look.x)).r));
	const vec2 cell = tex * kSize / kStep;
	const ivec2 base = ivec2(floor(cell)), last = textureSize(verts, 0).xy - 1;
	const float mid = 0.5 * (two.x + two.y), per = 2.0 / max(two.x - two.y, 1e-4);
	float votes = 0.0, all = 1e-6;
	for (int y = -2; y <= 3; y++)
		for (int x = -2; x <= 3; x++) {
			const ivec2 v = base + ivec2(x, y);
			const vec2 off = vec2(v) - cell;
			const float close = max(0.0, 1.0 - dot(off, off) / 9.0);
			const vec3 t = texelFetch(verts, ivec3(clamp(v, ivec2(0), last), int(p.look.x)), 0).rgb;
			const float inv = (t.r * 65280.0 + t.g * 255.0) / 65535.0, unlike = (t.b - gray) / 0.05;
			const float w = close * close * (0.03 + exp(-unlike * unlike));
			votes += w * clamp((inv - mid) * per, -1.0, 1.0), all += w;
		}
	return 0.5 + 0.5 * votes / all;
}

// The picture's share there: fading over 40 pixels from its edge and from the lens's
float Rim()
{
	const vec2 px = at.xy * kSize, rim = min(px, kSize - px);
	return clamp(min(min(rim.x, rim.y), at.z) / 40.0, 0.0, 1.0);
}

// How much of the pixel this draw takes; near: Near(), beside an edge
float Share(float near)
{
	const bool first = p.look.y > 0.5;
	float a = first ? Rim() : 1.0;
	if (p.look.z > 1.5)
		a *= first ? clamp((0.5 - near) * 8.0, 0.0, 1.0) : 1.0;
	else if (p.look.z > 0.5)
		a *= first ? clamp((near - 0.5) * 8.0, 0.0, 1.0) : step(0.5, near);
	return a;
}
