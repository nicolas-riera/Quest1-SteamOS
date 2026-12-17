#version 450
// A camera's share of an eye's picture (roomview_gpu.h). Blended front to back: each takes a share of what the cameras drawn
// before left (the target's alpha is what is taken). The first time round a camera gives what it sees: its picture fading over 40
// pixels from its edge and the lens's, and of its two surfaces beside an edge each only its own pixels. What nobody saw is filled the
// second time round: behind a near thing, with the gray of the surface behind it.
#extension GL_GOOGLE_include_directive : require
#include "roomview_warp_side.glsl"
layout(location = 0) out vec4 color;

void main()
{
	const float near = p.look.z > 0.5 ? Near() : 0.0, a = Share(near);
	float v = texture(cams, vec3(at.xy, p.look.x)).r;
	if (p.look.z > 1.5 && p.look.y < 0.5)
		v = mix(v, two.z, clamp((near - 0.5) * 8.0 + 1.0, 0.0, 1.0));
	// the sensor is linear in light, the room view decodes the picture's green as sRGB
	v = min(v * p.view.w, 1.0);
	const float y = v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1.0 / 2.4) - 0.055;
	color = vec4(0.0, y * a, 0.0, a);
}
