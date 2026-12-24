#version 450
// SPDX-License-Identifier: GPL-3.0-or-later
#extension GL_EXT_multiview : require
// A triangle over all of SteamVR's picture: native_gles_pass.cpp. Compiled into native_copy_spv.h (its first lines say how).
layout(push_constant) uniform Where { vec2 rows; float layer; };  // the source's row at the top and at the bottom, 0 to 1
layout(location = 0) out highp vec3 at;
void main() {
  vec2 p = vec2(gl_VertexIndex == 1 ? 2 : 0, gl_VertexIndex == 2 ? 2 : 0);
  at = vec3(p.x, mix(rows.x, rows.y, p.y), layer + float(gl_ViewIndex));
  gl_Position = vec4(p * 2 - 1, 0, 1);
}
