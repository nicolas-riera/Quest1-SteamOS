#version 450
// The depth pass of roomview_gpu.h: only the pixels that a draw takes wholly hide what is drawn after it.
// The discard is needed for another reason too. The Adreno 540 sorts a render pass's triangles into tiles first, makes a
// coarse depth of all of them, and drops what is behind it, as if each covered its pixels: with the first version of this, where
// a fragment was never discarded, only the last camera drawn was left (2026-12-17; test_roomview_gpu, "each camera's share").
// It needs a fragment shader anyway: a pipeline of a vertex shader alone with push constants reads outside any memory ("GPU PAGE
// FAULT" in dmesg).
#extension GL_GOOGLE_include_directive : require
#include "roomview_warp_side.glsl"

void main()
{
	if (p.look.y > 0.5 && Rim() < 0.999 || p.look.z > 0.5 && Share(Near()) < 0.999)
		discard;
}
