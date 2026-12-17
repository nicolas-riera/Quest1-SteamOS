// The four cameras as RoomviewGpu::Lens has them.
struct Camera
{
	vec4 right, down, ahead, pos; // its axes, its centre (device frame); right.w: its gain, down.w: |s|2 at the edge of what its lens lights
	vec4 x[3], y[3];              // the lens: RoomviewGpu::Lens
};
layout(std140, set = 0, binding = 2) uniform Cameras
{
	Camera cam[4];
};

// a point (from camera c's centre) -> its raw pixel, and how far that is inside the picture
vec3 Raw(int c, vec3 q)
{
	const float ahead = dot(q, cam[c].ahead.xyz);
	const vec2 s = vec2(dot(q, cam[c].right.xyz), dot(q, cam[c].down.xyz)) / (length(q) + max(ahead, 0.0));
	const float r = dot(s, s);
	const vec4 a = vec4(1.0, s, s.x * s.y), b = vec4(s * s, r, r * r), d = vec4(r * r * r, r * r * r * r, 0.0, 0.0);
	const vec2 px = vec2(dot(cam[c].x[0], a) + dot(cam[c].x[1], vec4(b.xy, b.zw * s.x)) + dot(cam[c].x[2], d * s.x),
	                     dot(cam[c].y[0], a) + dot(cam[c].y[1], vec4(b.xy, b.zw * s.y)) + dot(cam[c].y[2], d * s.y));
	const vec2 rim = min(px, vec2(640.0, 480.0) - px);
	return vec3(px / vec2(640.0, 480.0), ahead <= 0.0 || r > cam[c].down.w ? -1.0 : min(min(rim.x, rim.y), 310.0 - length(px - vec2(320.0, 240.0))));
}
