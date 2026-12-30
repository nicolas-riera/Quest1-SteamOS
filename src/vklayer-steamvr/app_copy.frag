#version 450
// quest1_appcopy.c: an app's picture as sRGB values, what Monado takes a stream buffer for
layout(constant_id = 0) const bool ENCODE = false; // the app's texture is read as linear light (an sRGB view)
layout(set = 0, binding = 0) uniform sampler2D app;
layout(push_constant) uniform Veil { layout(offset = 16) vec4 by; } veil; // SteamVR's behind its menu: gain, off, least (quest1_veil.h; 1, 0, 1: none)
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
void main()
{
	vec3 c = texture(app, uv).rgb;
	if (ENCODE) {
		c = clamp(c, 0.0, 1.0);
		c = mix(pow(c, vec3(0.41666667)) * 1.055 - 0.055, c * 12.92, lessThanEqual(c, vec3(0.0031308)));
	}
	color = vec4(max(c * veil.by.x - veil.by.y, c * veil.by.z), 1.0);
}
