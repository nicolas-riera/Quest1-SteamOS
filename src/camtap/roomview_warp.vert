#version 450
// One vertex of a camera's picture, seen from an eye (roomview_gpu.h). The picture is a mesh, a vertex every few pixels, each
// with the distance the depth gives it; the eye's picture is equidistant (the distance from its centre is the angle).
layout(push_constant) uniform Push
{
	vec4 from; // the camera's centre from the eye, device frame (x right, y up, -z forward), metres; w: where this draw's depth slice starts
	vec4 view; // x, y: the eye picture's pixels a radian over half its width and height; z: the depth slice's size; w: the camera's gain
	vec4 look; // x: the camera (layer); y: 1 = by how well it sees, 0 = whatever is left
} p;
layout(location = 0) in vec3 dir;      // unit, device frame
layout(location = 1) in vec2 at;       // in the raw picture, 0..1
layout(location = 2) in vec2 depth;    // 1 / distance from the camera, 1 = 8 per metre; how much to trust this camera here
layout(location = 0) out vec3 tex;     // at, the trust
invariant gl_Position;

void main()
{
	const float inv = max(depth.x * 8.0, 1.0 / 30.0);
	const vec3 q = p.from.xyz * inv + dir; // the point from the eye, times inv
	const float side = length(q.xy), th = atan(side, -q.z);
	const vec2 e = side > 1e-6 ? q.xy * (th / side) : vec2(0.0);
	const float near = clamp(inv / length(q) * 0.1, 0.0, 1.0);
	// over 100 degrees from straight ahead the picture has nothing: out of the clip volume
	gl_Position = vec4(e.x * p.view.x, -e.y * p.view.y, th > 1.75 ? 2.0 : p.from.w + (1.0 - near) * p.view.z, 1.0);
	tex = vec3(at, depth.y);
}
