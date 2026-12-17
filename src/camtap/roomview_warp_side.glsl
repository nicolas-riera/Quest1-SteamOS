// What share of the eye's pixel a draw takes (roomview_gpu.h).
#include "roomview_lens.glsl"
layout(push_constant) uniform Push
{
	vec4 from;
	vec4 view;
	vec4 look; // x: the camera; y: 1 = by how well it sees, 0 = whatever is left; z: the surface (roomview_warp.vert); w: the cameras drawn before
} p;
layout(set = 0, binding = 0) uniform sampler2DArray cams;
layout(set = 0, binding = 1) uniform sampler2DArray verts; // a texel a vertex; layers 4 to 7: the near surface's inverse distance, the far one's (high, low byte)
layout(set = 0, binding = 4) uniform sampler2DArray sides; // beside an edge: 0 the far surface .. 1 the near one; a: where that is known
layout(location = 0) in vec3 at; // in the raw picture, 0..1; pixels to the edge of what the lens lights
layout(location = 1) in vec3 two;
layout(location = 2) in vec4 ray; // unit, device frame; the inverse distance along it

const vec2 kSize = vec2(640.0, 480.0);

// Beside an edge (roomview_side_vote.frag made the picture of it), at a place in camera c's picture: 0 the far surface .. 1 the near one
float Side(vec2 tex, int c)
{
	const vec4 s = texture(sides, vec3(tex, c));
	return s.r / max(s.a, 1e-3);
}

// The most of it 2 pixels around: the lens mixes the two surfaces there, and the hand's light on the wall's side of its outline was a
// second outline of it, drawn where the wall is (2026-12-17). The far surface ends before that; less so when it is nearly as near (step:
// the difference of the inverse distances)
float Around(vec2 tex, int c, float step)
{
	const vec2 d = 2.5 * clamp(step - 0.3, 0.0, 1.0) / kSize;
	return max(max(Side(tex + vec2(d.x, 0.0), c), Side(tex - vec2(d.x, 0.0), c)), max(Side(tex + vec2(0.0, d.y), c), Side(tex - vec2(0.0, d.y), c)));
}

float Near() { return p.look.z > 1.5 ? Around(at.xy, int(p.look.x), (two.x - two.y) * 8.0) : Side(at.xy, int(p.look.x)); }

// The picture's share there: fading over 40 pixels from its edge and from the lens's
float Rim()
{
	const vec2 px = at.xy * kSize, rim = min(px, kSize - px);
	return clamp(min(min(rim.x, rim.y), at.z) / 40.0, 0.0, 1.0);
}

// Whether camera c sees this point, or sees through it: then it drew what is to be seen there, and this camera, whose depth is
// never quite the same, would draw it a second time beside that (2026-12-17: pieces of a sleeve on the desk beside it, fingers twice).
// What is left for this one is what something hides from c.
bool Seen(int c)
{
	const vec3 q = cam[int(p.look.x)].pos.xyz - cam[c].pos.xyz + ray.xyz / ray.w;
	const vec3 raw = Raw(c, q);
	if (raw.z < 50.0)
		return false;
	const vec2 cell = raw.xy * kSize / 8.0;
	const ivec2 base = ivec2(floor(cell));
	const vec2 f = cell - vec2(base);
	const bool edge = texture(sides, vec3(raw.xy, c)).a > 0.5; // two surfaces there, or the mesh as it is
	const int layer = edge ? c + 4 : c;
	const vec4 t = mix(mix(texelFetch(verts, ivec3(base, layer), 0), texelFetch(verts, ivec3(base + ivec2(1, 0), layer), 0), f.x),
	                   mix(texelFetch(verts, ivec3(base + ivec2(0, 1), layer), 0), texelFetch(verts, ivec3(base + ivec2(1, 1), layer), 0), f.x), f.y);
	const vec2 inv = (t.rb * 65280.0 + t.ga * 255.0) / 65535.0 * 8.0;
	return (!edge || Around(raw.xy, c, inv.x - inv.y) > 0.5 ? inv.x : inv.y) < 1.12 / length(q) + 0.08;
}

// How much of the pixel this draw takes; near: Near(), beside an edge
float Share(float near)
{
	const bool first = p.look.y > 0.5;
	float a = first ? Rim() : 1.0;
	if (p.look.z > 1.5)
		a *= first ? clamp((0.5 - near) * 8.0, 0.0, 1.0) : 1.0;
	else if (p.look.z > 0.5)
		a *= first ? clamp((near - 0.4) * 8.0, 0.0, 1.0) : step(0.4, near);
	for (int before = int(p.look.w); before > 0 && a > 0.0; before /= 8)
		if (Seen(before % 8 - 1))
			a = 0.0;
	return a;
}
