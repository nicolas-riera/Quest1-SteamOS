#version 450
// SPDX-License-Identifier: GPL-3.0-or-later
#extension GL_EXT_multiview : require
// Red for the left eye, green for the right one.
layout(location = 0) out vec4 colour;
void main() { colour = gl_ViewIndex == 0 ? vec4(1, 0, 0, 1) : vec4(0, 1, 0, 1); }
