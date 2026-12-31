#version 450
layout(set = 0, binding = 0) uniform U { vec4 u; };
layout(input_attachment_index = 0, set = 1, binding = 0) uniform subpassInput before;
layout(location = 0) out vec4 color;
void main() { color = vec4(subpassLoad(before).rgb * 0 + u.rgb, 0) + vec4(0, 0.5, 0, 1); }
