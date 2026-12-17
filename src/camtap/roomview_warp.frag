#version 450
// A camera's share of an eye's picture (roomview_gpu.h). Blended front to back: each takes a share of what the cameras drawn
// before left (the target's alpha is what is taken). The first time round a camera gives what it sees well, the second time whatever is
// left.
#extension GL_GOOGLE_include_directive : require
#include "roomview_warp_share.glsl"
layout(set = 0, binding = 0) uniform sampler2DArray cams;
layout(location = 0) out vec4 color;

void main()
{
	const float a = Share();
	// the sensor is linear in light, the room view decodes the picture's green as sRGB
	const float v = min(texture(cams, vec3(at.xy, p.look.x)).r * p.view.w, 1.0);
	const float y = v <= 0.0031308 ? v * 12.92 : 1.055 * pow(v, 1.0 / 2.4) - 0.055;
	color = vec4(0.0, y * a, 0.0, a);
}
