#version 450
// SPDX-License-Identifier: GPL-3.0-or-later
// A triangle over all of the picture: native_gles_check.cpp, check_vulkan. Compiled into native_check_spv.h (its first lines say how).
void main() { gl_Position = vec4(gl_VertexIndex == 1 ? 3 : -1, gl_VertexIndex == 2 ? 3 : -1, 0, 1); }
