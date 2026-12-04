// q1handviz: what both eyes' draws of a hand picture share (q1handviz.cpp, struct Uniforms, same layout).
// Everything is in the hand device's frame. The picture is the quad's plane seen from each eye: the quad goes
// through C with axes ax (right), ay (up) and normal nz (toward the eyes), 2 * half wide.
layout(std140, set = 0, binding = 0) uniform Uniforms
{
	vec4 skin[72];   // 24 bones, rows of 3x4: Meta's bind pose -> device frame (scale included)
	vec4 eyePos[2];  // xyz
	vec4 ax, ay, nz; // the quad's axes, xyz
	vec4 proj[2];    // per eye: dot(E - C, nz), dot(C - E, ax), dot(C - E, ay), half
	vec4 params;     // x: pinched (tips glow), y: near, z: far, w: the hand is drawn (else only the button)
	vec4 button;     // xyz: centre, w: radius (0: not shown)
	vec4 buttonFlags; // x: Oculus mark (else Menu), y: pressed
} u;

layout(push_constant) uniform Push
{
	int eye;
} pc;

// p seen from the eye, onto the quad's plane: x and y on the plane over half, depth from near to far
vec4 Project(vec3 p)
{
	vec3 rel = p - u.eyePos[pc.eye].xyz;
	float x = dot(rel, u.ax.xyz), y = dot(rel, u.ay.xyz), z = dot(rel, u.nz.xyz); // z < 0 in front
	vec4 q = u.proj[pc.eye];
	float n = u.params.y, f = u.params.z;
	return vec4((x * q.x + q.y * z) / q.w, -(y * q.x + q.z * z) / q.w, f * (-z - n) / (f - n), -z);
}

// The picture is an sRGB image (the format of vrclient's copy of it: a copy between the two formats took the
// Adreno driver a 4.5 MB allocation each time, 2026-12-02): colours are chosen in sRGB terms, written linear.
vec3 Linear(vec3 c)
{
	return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}
