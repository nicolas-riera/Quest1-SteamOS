#version 450
// A camera's share of an eye's picture (roomview_gpu.h). Blended front to back: each takes a share of what the cameras drawn
// before left (the target's alpha is what is taken). The first time round a camera's share is how well it sees the point:
// its picture's edge fades over 40 pixels, and where its mesh is pulled apart (between an object and what is behind
// it, where this camera does not see what the eye sees) it leaves the place to the others. What nobody saw well is
// filled the second time round.
layout(push_constant) uniform Push
{
	vec4 from;
	vec4 view;
	vec4 look;
} p;
layout(set = 0, binding = 0) uniform sampler2DArray cams;
layout(location = 0) in vec3 tex;
layout(location = 0) out vec4 color;

const vec2 kSize = vec2(640.0, 480.0);

void main()
{
	float a = 1.0;
	if (p.look.y > 0.0) {
		const vec2 px = tex.xy * kSize, rim = min(px, kSize - px);
		a = clamp(min(rim.x, rim.y) / 40.0, 0.0, 1.0);
		// how fast the eye's picture leaves the camera's: the slope of 1 / distance over the camera's picture (a pixel), times
		// the ~9 cm between the two and the ~191 pixels a radian. Over a third of a pixel a pixel, the mesh is an edge
		const vec2 tx = dFdx(px), ty = dFdy(px);
		const float ix = dFdx(tex.z), iy = dFdy(tex.z), det = abs(tx.x * ty.y - tx.y * ty.x);
		float s = 17.0 / 0.35 * length(vec2(ty.y * ix - tx.y * iy, tx.x * iy - ty.x * ix)) / max(det, 1e-6);
		s *= s;
		a /= 1.0 + s * s;
	}
	// the sensor is linear in light, the room view decodes the picture's green as sRGB
	const float v = min(texture(cams, vec3(tex.xy, p.look.x)).r * p.view.w, 1.0);
	const float y = v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1.0 / 2.4) - 0.055;
	color = vec4(0.0, y * a, 0.0, a);
}
