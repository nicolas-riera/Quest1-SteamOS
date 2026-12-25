// What native_gles.cpp decides, without a driver: tests/test_encore.py.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

namespace venture::gfx::native_gles {
// A driver that crashes takes the game with it, before anything can be said. So each start is noted in a file and struck out
// once pictures were shown; after three that were not, ANGLE. A new engine tries again: the note names the one it is about.
struct Tries {
  int count = 0;
};
inline constexpr int kTries = 3;
inline Tries read_tries(std::string_view text, std::string_view engine) {
  const auto space = text.find(' ');
  if (space == text.npos || space == 0 || space > 3 || text.substr(space + 1) != engine) return {};
  int n = 0;
  for (char c : text.substr(0, space)) {
    if (c < '0' || c > '9') return {};
    n = n * 10 + (c - '0');
  }
  return {n};
}
inline std::string write_tries(Tries t, std::string_view engine) { return std::to_string(t.count) + ' ' + std::string(engine); }

// What the checks found (native_gles_check.cpp), kept beside the note for the next starts of the same engine.
struct Found {
  // The way to share that is right (native_gles_internal.h, kSharings; -1: none) for a picture of one layer, in sRGB8, RGBA8, RGBA16F
  // and RGB10_A2, and then for one of two layers.
  std::array<int, 8> sharing{-1, -1, -1, -1, -1, -1, -1, -1};
  bool drawn_fd = false;                       // OpenGL's work before Vulkan's by a descriptor (else glFinish)
  bool single = false, layered = false;        // a game may draw into the shared memory itself, as games do (else a copy is made)
  bool foveated = false;
  std::array<int, 16> copying{};               // the way into SteamVR's image for each copy_kind (native_gles_internal.h, CopyWay; -1: none)
  enum Resolves { unknown, every_view, one_view } resolves = unknown;  // two views, 4 samples, in one Vulkan pass that draws
};
inline constexpr std::size_t copy_kind(bool converted, bool turned, bool scaled, bool layered) {
  return std::size_t(converted) | std::size_t(turned) << 1 | std::size_t(scaled) << 2 | std::size_t(layered) << 3;
}
inline std::string write_found(const Found& f, std::string_view engine) {
  std::string text;
  for (int way : f.sharing) text += way < 0 ? '-' : char('0' + way);
  for (bool b : {f.drawn_fd, f.single, f.layered, f.foveated}) text += b ? '1' : '0';
  text += char('0' + int(f.resolves));
  for (int way : f.copying) text += way < 0 ? '-' : char('0' + way);
  return text + ' ' + std::string(engine);
}
inline std::optional<Found> read_found(std::string_view text, std::string_view engine) {
  if (text.size() < 31 || text[29] != ' ' || text.substr(30) != engine) return std::nullopt;
  Found f;
  for (std::size_t i = 0; i < 29; ++i) {
    const char c = text[i], most = i < 8 ? '6' : i < 12 ? '1' : i < 13 ? '2' : '3';
    if ((c < '0' || c > most) && !((i < 8 || i >= 13) && c == '-')) return std::nullopt;
    if (i < 8) f.sharing[i] = c == '-' ? -1 : c - '0';
    if (i >= 13) f.copying[i - 13] = c == '-' ? -1 : c - '0';
  }
  f.drawn_fd = text[8] == '1', f.single = text[9] == '1', f.layered = text[10] == '1', f.foveated = text[11] == '1';
  f.resolves = Found::Resolves(text[12] - '0');
  return f;
}
// Of stripes one pixel wide (RGBA8, n pixels), how many are still there, in percent.
inline int stripes_left(const std::uint8_t* row, int n) {
  int changes = 0;
  for (int i = 1; i < n; ++i) changes += std::abs(int(row[i * 4]) - int(row[(i - 1) * 4])) > 128;
  return changes * 100 / (n - 1);
}

// The game sees what the driver has, less what would let it past the engine: memory and semaphores of other processes, and
// Android's buffers, which are objects of the engine's here.
constexpr bool extension_shown(std::string_view name) {
  for (std::string_view no : {"GL_EXT_memory_object", "GL_EXT_semaphore", "GL_EXT_external_buffer", "GL_ANDROID_extension_pack_es31a_",
                              "GL_EXT_protected_textures", "GL_QCOM_frame_extrapolation", "GL_QCOM_motion_estimation"})
    if (name.starts_with(no)) return false;
  return name.starts_with("GL_");
}
constexpr bool command_blocked(std::string_view name) {
  for (std::string_view no : {"MemoryObject", "Semaphore", "StorageMem", "ImportMemory", "Win32", "FdEXT", "StorageExternal"})
    if (name.find(no) != name.npos) return true;
  return name.ends_with("ANGLE") || name.ends_with("CHROMIUM");
}

// Fixed foveation. The levels of VrApi and XR_FB_foveation (0 none, 1 low, 2 medium, 3 high, 4 high top), as the last runtime for
// the Quest 1 sets them (read in its libvrapiimpl.so): full density inside an ellipse of these angles from the middle of
// the lens, then 1 / (gain * r^2 - (gain - 1)), r the distance in ellipses, and never less than the last number.
struct Foveation {
  float x_degrees, y_degrees, gain, least;
};
inline constexpr Foveation kFoveation[] = {
    {90, 90, 1, 1}, {19.9707f, 25.6355f, 1, .125f}, {17.3554f, 18.5378f, 1.25f, .125f}, {13.0213f, 14.2784f, 1.125f, 0},
    {13.0213f, 14.2784f, 1.125f, 0}};
// glTextureFoveationParametersQCOM's: the point looked at in -1..1 of the picture (rows from the bottom), the gains, the area.
struct FocalPoint {
  float x, y, gain_x, gain_y, area;
};
inline FocalPoint focal_point(const Foveation& f, const std::array<float, 4>& fov) {
  const float left = std::tan(fov[0]), right = std::tan(fov[1]), up = std::tan(fov[2]), down = std::tan(fov[3]);
  const float width = right - left, height = up - down, degree = 3.14159265f / 180;
  if (!(width > 0) || !(height > 0)) return {0, 0, 0, 0, 0};
  const float rx = 2 * std::tan(f.x_degrees * degree) / width, ry = 2 * std::tan(f.y_degrees * degree) / height;
  return {-(left + right) / width, -(up + down) / height, std::sqrt(f.gain) / rx, std::sqrt(f.gain) / ry, f.gain - 1};
}
// A texel of a format as native_gles_share.cpp numbers them (sRGB8, RGBA8, RGBA16F, RGB10_A2), as the drivers store it, in 8 bits.
inline std::array<std::uint8_t, 4> eight_bits(int format, const std::uint8_t* bytes) {
  if (format < 2) return {bytes[0], bytes[1], bytes[2], bytes[3]};
  std::array<std::uint8_t, 4> out{};
  if (format == 3) {
    const std::uint32_t all = bytes[0] | bytes[1] << 8 | bytes[2] << 16 | std::uint32_t(bytes[3]) << 24;
    return {std::uint8_t((all & 1023) >> 2), std::uint8_t((all >> 10 & 1023) >> 2), std::uint8_t((all >> 20 & 1023) >> 2),
            std::uint8_t((all >> 30) * 85)};
  }
  for (std::size_t i = 0; i < 4; ++i) {
    const int half = bytes[i * 2] | bytes[i * 2 + 1] << 8, exponent = half >> 10 & 31;
    const float value = std::ldexp(float((half & 1023) + (exponent ? 1024 : 0)), (exponent ? exponent : 1) - 25);
    out[i] = half >> 15 ? 0 : std::uint8_t(std::min(value, 1.f) * 255 + .5f);  // (infinities are 1)
  }
  return out;
}

// What native_gles_look.cpp found in one picture, at three places on its way: OpenGL's texture, the same memory in Vulkan, SteamVR's image.
struct Seen {
  bool there = false;  // it could be read
  std::array<std::array<std::uint8_t, 4>, 5> points{};  // the middle, then the middles of the quarters
  double mean = 0;     // of all channels but alpha, 0 to 255
  int lit = 0;         // percent of the texels that are not black
};
// `rgba`: width x height texels of 8 bits a channel.
inline Seen look_at(const std::uint8_t* rgba, std::uint32_t width, std::uint32_t height) {
  Seen s;
  s.there = true;
  const std::uint32_t at[5][2] = {{2, 2}, {1, 1}, {3, 1}, {1, 3}, {3, 3}};
  for (std::size_t i = 0; i < 5; ++i) {
    const auto* p = rgba + (std::size_t(height * at[i][1] / 4) * width + width * at[i][0] / 4) * 4;
    s.points[i] = {p[0], p[1], p[2], p[3]};
  }
  std::uint64_t sum = 0, lit = 0;
  const std::size_t n = std::size_t(width) * height;
  for (std::size_t i = 0; i < n; ++i) {
    const auto* p = rgba + i * 4;
    sum += p[0] + p[1] + p[2];
    lit += std::max({p[0], p[1], p[2]}) > 8;
  }
  s.mean = n ? double(sum) / double(n) / 3 : 0;
  s.lit = n ? int(lit * 100 / n) : 0;
  return s;
}
// made_srgb: SteamVR's holds other bytes for the same light.
inline const char* verdict(const Seen& game, const Seen& shared, const Seen& steamvr, bool made_srgb = false) {
  const auto black = [](const Seen& s) { return s.there && s.lit == 0 && s.mean < 1; };
  const auto far = [](const Seen& a, const Seen& b) { return a.there && b.there && std::abs(a.mean - b.mean) > 16; };
  if (black(game) && !black(shared) && shared.there) return "Vulkan sees more than OpenGL does";
  if (black(game)) return "the game drew it black";
  if (black(shared)) return "Vulkan does not see what OpenGL drew";
  if (far(game, shared)) return "Vulkan sees another picture than OpenGL";
  if (black(steamvr)) return "the copy into SteamVR's image is black";
  if (!made_srgb && far(shared, steamvr)) return "SteamVR's image is another picture";
  if (!steamvr.there) return "there, as far as it was read";
  return "SteamVR has the picture";
}
// What the wait for a copy protects: OpenGL must not draw over a picture that Vulkan still copies into SteamVR's (nothing else orders the two,
// native_gles_internal.h). This is the first frame whose end must find a picture's copy done, the copy made at the end of `frame`: the game draws
// over it `apart` frames after its last use, right after that end. `apart` is the shortest there ever was for this picture; 0, not known yet, is
// waited for there and then. Until 2026-12-25 every end waited for the copy of the frame before, whatever picture it was of: the GPU never had
// more than one frame of a game's, and one that was late held the game's next one up as well.
constexpr std::uint64_t needed_at(std::uint64_t frame, std::uint64_t apart) {
  return frame + std::clamp<std::uint64_t>(apart, 1, 3) - 1;
}
// 0 so far: none known. Used twice in one frame (an eye each) says as little as the first time: 1.
constexpr std::uint64_t shortest(std::uint64_t so_far, std::uint64_t now) {
  now = std::max<std::uint64_t>(now, 1);
  return so_far ? std::min(so_far, now) : now;
}
inline float density(const FocalPoint& p, float x, float y) {
  const float dx = (x - p.x) * p.gain_x, dy = (y - p.y) * p.gain_y;
  return 1 / std::max(dx * dx + dy * dy - p.area, 1.f);
}
}  // namespace venture::gfx::native_gles
