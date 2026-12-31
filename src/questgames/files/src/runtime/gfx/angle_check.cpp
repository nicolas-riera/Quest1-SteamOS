// SPDX-License-Identifier: GPL-3.0-or-later
#include "gfx/angle_check.h"

#include <array>
#include <exception>

#include "gfx/angle.h"
#include "gfx/gpu_device.h"

namespace venture::gfx {
std::string check_angle() {
  try {
    const auto& gpu = gpu_device();  // throws, with the reason
    if (!angle_shared_device()) return angle_error().empty() ? "no device in common" : angle_error();
    if (!gpu.queue) return "no queue";
  } catch (const std::exception& e) {
    return angle_error().empty() ? e.what() : e.what() + (" (" + angle_error() + ")");
  }
  const auto display = angle_display();
  const auto choose = angle_function<PFNEGLCHOOSECONFIGPROC>("eglChooseConfig");
  const auto create = angle_function<PFNEGLCREATECONTEXTPROC>("eglCreateContext");
  const auto surface = angle_function<PFNEGLCREATEPBUFFERSURFACEPROC>("eglCreatePbufferSurface");
  const auto current = angle_function<PFNEGLMAKECURRENTPROC>("eglMakeCurrent");
  if (!choose || !create || !surface || !current) return "no EGL functions";
  constexpr EGLint wanted[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                               EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
  constexpr EGLint version[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE}, size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
  EGLConfig config{};
  EGLint count = 0;
  if (!choose(display, wanted, &config, 1, &count) || !count) return "no configuration for OpenGL ES 3";
  const auto context = create(display, config, EGL_NO_CONTEXT, version);
  const auto target = surface(display, config, size);
  if (!context || !target || !current(display, target, target, context)) return "no context for OpenGL ES 3";
  angle_function<PFNGLCLEARCOLORPROC>("glClearColor")(0, 1, 0, 1);
  angle_function<PFNGLCLEARPROC>("glClear")(GL_COLOR_BUFFER_BIT);
  std::array<unsigned char, 4> pixel{};
  angle_function<PFNGLREADPIXELSPROC>("glReadPixels")(8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
  const auto error = angle_function<PFNGLGETERRORPROC>("glGetError")();
  if (error) return "OpenGL error " + std::to_string(error);
  return pixel == std::array<unsigned char, 4>{0, 255, 0, 255} ? "" : "what it drew is not there";
}
}  // namespace venture::gfx
