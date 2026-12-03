#version 450
// quest1_modifier_record.c (2026-12-03): a Steam Link VR inset, made smaller to the size it is shown at, into a tile
// of the copy below the atlas, for distort_layered_identity.frag to read with one tap (qcp_inset_in_distortion). The
// inset comes out ~1.8 times smaller than it was rendered: four bilinear taps spread over its footprint (offset in
// push constants) stand in for a mip chain, read straight from the NV12 frame through the conversion.
layout(set = 0, binding = 0) uniform sampler2D nv12;
layout(push_constant) uniform Down
{
	vec4 src; // the inset's view in the frame: u0 v0 u1 v1
	vec2 off; // the taps' offset from the centre, in the frame's uv
} down;
layout(location = 0) in vec2 uv; // 0..1 over the tile
layout(location = 0) out vec4 color;
void main()
{
	vec2 at = mix(down.src.xy, down.src.zw, uv), d = down.off;
	vec3 t = texture(nv12, at + vec2(-d.x, -d.y)).rgb + texture(nv12, at + vec2(d.x, -d.y)).rgb +
	         texture(nv12, at + vec2(-d.x, d.y)).rgb + texture(nv12, at + vec2(d.x, d.y)).rgb;
	color = vec4(t * 0.25, 1.0);
}
