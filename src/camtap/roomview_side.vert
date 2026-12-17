#version 450
// The cells beside an edge (camera_layers.h) laid over the camera's own picture, for the two passes that decide which of the two
// surfaces each of its pixels belongs to (roomview_side_match.frag, roomview_side_vote.frag).
layout(location = 0) in vec3 dir;   // unit, device frame
layout(location = 1) in vec3 at;    // in the raw picture, 0..1; pixels to the edge of what the lens lights
layout(location = 2) in vec4 depth; // 1 / distance from the camera, 1 = 8 per metre: near surface, far, the only one; the far one's gray
layout(location = 0) out vec3 ray;
layout(location = 1) out vec3 tex;
layout(location = 2) out vec2 two;

void main()
{
	gl_Position = vec4(at.xy * 2.0 - 1.0, 0.0, 1.0);
	ray = dir, tex = at, two = depth.xy;
}
