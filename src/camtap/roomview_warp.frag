#version 450
// A camera's share of an eye's picture (roomview_gpu.h). Blended front to back: each takes a share of what the cameras drawn
// before left (the target's alpha is what is taken). The first time round a camera's share is how well it sees the point:
// its picture's edge fades over 40 pixels, and beside something nearer, where it does not see what the eye sees, the driver
// trusts it less (camera_views.h, Trust). What nobody saw well is filled the second time round.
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
		a = clamp(min(rim.x, rim.y) / 40.0, 0.0, 1.0) * tex.z;
	}
	// the sensor is linear in light, the room view decodes the picture's green as sRGB
	const float v = min(texture(cams, vec3(tex.xy, p.look.x)).r * p.view.w, 1.0);
	const float y = v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1.0 / 2.4) - 0.055;
	color = vec4(0.0, y * a, 0.0, a);
}
