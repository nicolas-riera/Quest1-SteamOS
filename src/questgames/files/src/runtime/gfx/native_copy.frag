#version 450
// SPDX-License-Identifier: GPL-3.0-or-later
// The game's bytes, read as they are; `encoded`: they are sRGB, and SteamVR's image will encode them again.
layout(constant_id = 0) const bool encoded = false;
layout(set = 0, binding = 0) uniform highp sampler2DArray picture;
layout(location = 0) in highp vec3 at;
layout(location = 0) out highp vec4 colour;
void main() {
  colour = texture(picture, at);
  if (encoded) colour.rgb = mix(pow((colour.rgb + 0.055) / 1.055, vec3(2.4)), colour.rgb / 12.92, lessThanEqual(colour.rgb, vec3(0.04045)));
}
