// What a game will ask of the two drivers together, tried on small pictures: at a new engine's first start, and by
// `encore-engine --gles-check`, which prints a line for each. A thing that does not work is not used; the lines say what it was.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "gfx/native_check_spv.h"
#include "gfx/native_gles_internal.h"
#include "gfx/native_gles_rules.h"

namespace venture::gfx::native_gles {
namespace {
constexpr std::uint32_t kWidth = 1216, kHeight = 1344;  // an eye of the Quest 1
using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point begin) { return std::chrono::duration<double, std::milli>(Clock::now() - begin).count(); }

// --- reading an image back
// Pieces of an image that OpenGL drew in, one after the other, as Vulkan sees them.
void read(const Storage& s, VkImage image, std::vector<VkBufferImageCopy>& pieces, Buffer& to) {
  submit([&](VkCommandBuffer c) {
    take(c, s, image);
    vk.CmdCopyImageToBuffer(c, image, VK_IMAGE_LAYOUT_GENERAL, to.buffer, std::uint32_t(pieces.size()), pieces.data());
    give(c, s, image);
    to_host(c);
  }, true, true);
}

// --- the picture: another colour in each quarter of each layer, so that one turned, moved, swapped or read with another tiling shows
constexpr std::uint8_t kColours[2][4][3] = {{{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 0}},
                                            {{0, 255, 255}, {255, 0, 255}, {255, 255, 255}, {0, 0, 0}}};
// A texel of one of the four formats as 0 or 255 a channel; anything between as it is, roughly.
std::array<std::uint8_t, 3> texel_of(VkFormat format, const std::uint8_t* bytes) {
  if (format == VK_FORMAT_R16G16B16A16_SFLOAT) {
    std::array<std::uint8_t, 3> out{};
    for (int i = 0; i < 3; ++i) {
      std::uint16_t half;
      std::memcpy(&half, bytes + i * 2, 2);
      out[std::size_t(i)] = half == 0 ? 0 : half == 0x3c00 ? 255 : 127;
    }
    return out;
  }
  if (format == VK_FORMAT_A2B10G10R10_UNORM_PACK32) {
    std::uint32_t all;
    std::memcpy(&all, bytes, 4);
    return {std::uint8_t((all & 1023) >> 2), std::uint8_t((all >> 10 & 1023) >> 2), std::uint8_t((all >> 20 & 1023) >> 2)};
  }
  return {bytes[0], bytes[1], bytes[2]};
}
void compare(const Storage& storage) {
  const auto layers = storage.shape.layers;
  const int w = int(storage.shape.width) / 2, h = int(storage.shape.height) / 2;
  std::vector<VkBufferImageCopy> places;
  for (std::uint32_t layer = 0; layer < layers; ++layer)
    for (int q = 0; q < 4; ++q)
      for (int corner = 0; corner < 2; ++corner) {
        VkBufferImageCopy r{};
        r.bufferOffset = places.size() * 8;
        r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
        r.imageOffset = {q % 2 * w + (corner ? w - 2 : 1), q / 2 * h + (corner ? h - 2 : 1), 0};
        r.imageExtent = {1, 1, 1};
        places.push_back(r);
      }
  for (auto image : {storage.image, storage.srgb, storage.bytes}) {  // each of the images that share the bytes
    if (!image) continue;
    Buffer seen(places.size() * 8);
    read(storage, image, places, seen);
    int wrong = 0;
    std::string first;
    for (std::size_t i = 0; i < places.size(); ++i) {
      const auto texel = texel_of(storage.shape.format, seen.bytes + i * 8);
      const auto* c = kColours[i / 8][i / 2 % 4];
      if (!std::memcmp(texel.data(), c, 3)) continue;
      if (!wrong++)
        first = std::format("layer {} quarter {}: {:02x}{:02x}{:02x} for {:02x}{:02x}{:02x}{}", i / 8, i / 2 % 4, texel[0], texel[1],
                            texel[2], c[0], c[1], c[2], image == storage.image ? "" : " (in the other encoding)");
    }
    if (wrong) stop(std::format("Vulkan sees {} of {} places in other colours; {}", wrong, places.size(), first));
  }
}

struct Texture {  // one of the check's own, with its framebuffer, both bound
  GLuint name = 0, framebuffer = 0;
  GLenum target;
  std::uint32_t width, height;
  std::shared_ptr<Storage> storage;
  // way: to share, -1: the one that is right for the format, -2: none, OpenGL's own
  Texture(std::uint32_t layers, VkFormat format, int way = -1, std::uint32_t w = kWidth, std::uint32_t h = kHeight)
      : target(layers > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D), width(w), height(h) {
    gl_error();
    gl<PFNGLGENTEXTURESPROC>("glGenTextures")(1, &name);
    gl<PFNGLBINDTEXTUREPROC>("glBindTexture")(target, name);
    gl<PFNGLGENFRAMEBUFFERSPROC>("glGenFramebuffers")(1, &framebuffer);
    gl<PFNGLBINDFRAMEBUFFERPROC>("glBindFramebuffer")(GL_FRAMEBUFFER, framebuffer);
    gl<PFNGLVIEWPORTPROC>("glViewport")(0, 0, GLsizei(w), GLsizei(h));
    if (way == -2) {
      gl<PFNGLTEXSTORAGE3DPROC>("glTexStorage3D")(target, 1, GL_RGBA8, kWidth, kHeight, GLsizei(layers));
      return;
    }
    storage = allocate_in(way < 0 ? way_for({w, h, layers, 1, format}) : way, target, {w, h, layers, 1, format});
    storage->texture = name;
  }
  Texture(const Texture&) = delete;
  ~Texture() {
    try {
      gl<PFNGLBINDFRAMEBUFFERPROC>("glBindFramebuffer")(GL_FRAMEBUFFER, 0);
      gl<PFNGLDELETEFRAMEBUFFERSPROC>("glDeleteFramebuffers")(1, &framebuffer);
      gl<PFNGLDELETETEXTURESPROC>("glDeleteTextures")(1, &name);
      gl_error();
    } catch (...) {
    }
  }
  void attach(std::uint32_t layer) const {
    if (target == GL_TEXTURE_2D_ARRAY)
      gl<PFNGLFRAMEBUFFERTEXTURELAYERPROC>("glFramebufferTextureLayer")(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, name, 0, GLint(layer));
    else
      gl<PFNGLFRAMEBUFFERTEXTURE2DPROC>("glFramebufferTexture2D")(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, name, 0);
    complete();
  }
  void complete() const {
    check_gl("attaching it");
    if (const auto s = gl<PFNGLCHECKFRAMEBUFFERSTATUSPROC>("glCheckFramebufferStatus")(GL_FRAMEBUFFER); s != GL_FRAMEBUFFER_COMPLETE)
      stop(std::format("the framebuffer is not complete ({:#x})", s));
  }
};
void clear_quarters(const Texture& t, std::uint32_t layers) {
  const int w = int(t.width) / 2, h = int(t.height) / 2;
  gl<PFNGLENABLEPROC>("glEnable")(GL_SCISSOR_TEST);
  for (std::uint32_t layer = 0; layer < layers; ++layer) {
    t.attach(layer);
    for (int q = 0; q < 4; ++q) {
      const auto* c = kColours[layer][q];
      gl<PFNGLSCISSORPROC>("glScissor")(q % 2 * w, q / 2 * h, w, h);
      gl<PFNGLCLEARCOLORPROC>("glClearColor")(c[0] / 255.f, c[1] / 255.f, c[2] / 255.f, 1);
      gl<PFNGLCLEARPROC>("glClear")(GL_COLOR_BUFFER_BIT);
    }
  }
  gl<PFNGLDISABLEPROC>("glDisable")(GL_SCISSOR_TEST);
  check_gl("clearing it");
}
std::string exchange(VkFormat format, std::uint32_t layers, int way = -1) {
  Texture t(layers, format, way);
  clear_quarters(t, layers);
  compare(*t.storage);
  return t.storage->about;
}
// Vulkan clears a texture thirty times, the last time in another colour, and OpenGL reads it once that is done.
void other_way(std::uint32_t layers) {
  Texture t(layers, VK_FORMAT_R8G8B8A8_UNORM);
  t.attach(layers - 1);
  submit([&](VkCommandBuffer c) {
    const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers};
    for (int i = 0; i < 30; ++i) {
      const VkClearColorValue colour{{i == 29 ? 0.f : 1.f, i == 29 ? 1.f : 0.f, 0, 1}};
      vk.CmdClearColorImage(c, t.storage->image, VK_IMAGE_LAYOUT_GENERAL, &colour, 1, &all);
      barrier(c, t.storage->image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, 1, layers);
    }
  }, true, true);
  std::uint8_t texel[4]{};
  gl<PFNGLREADPIXELSPROC>("glReadPixels")(kWidth / 2, kHeight / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, texel);
  check_gl("glReadPixels");
  if (texel[0] != 0 || texel[1] != 255)
    stop(std::format("OpenGL read {:02x}{:02x}{:02x} where Vulkan's last colour is 00ff00", texel[0], texel[1], texel[2]));
}

// --- drawing, as games do
}  // namespace
GLuint make_program(const char* vertex, const char* fragment) {
  const auto create = gl<PFNGLCREATESHADERPROC>("glCreateShader");
  const GLuint p = gl<PFNGLCREATEPROGRAMPROC>("glCreateProgram")();
  for (auto [type, text] : {std::pair{GLenum(GL_VERTEX_SHADER), vertex}, std::pair{GLenum(GL_FRAGMENT_SHADER), fragment}}) {
    const GLuint s = create(type);
    gl<PFNGLSHADERSOURCEPROC>("glShaderSource")(s, 1, &text, nullptr);
    gl<PFNGLCOMPILESHADERPROC>("glCompileShader")(s);
    GLint ok = 0;
    gl<PFNGLGETSHADERIVPROC>("glGetShaderiv")(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
      char log[300]{};
      gl<PFNGLGETSHADERINFOLOGPROC>("glGetShaderInfoLog")(s, sizeof(log), nullptr, log);
      stop(std::string("a shader does not compile: ") + log);
    }
    gl<PFNGLATTACHSHADERPROC>("glAttachShader")(p, s);
    gl<PFNGLDELETESHADERPROC>("glDeleteShader")(s);
  }
  gl<PFNGLLINKPROGRAMPROC>("glLinkProgram")(p);
  GLint ok = 0;
  gl<PFNGLGETPROGRAMIVPROC>("glGetProgramiv")(p, GL_LINK_STATUS, &ok);
  if (!ok) stop("a program does not link");
  return p;
}
namespace {
void draw(const char* vertex, const char* fragment, int times = 1) {
  const GLuint p = make_program(vertex, fragment);
  gl<PFNGLUSEPROGRAMPROC>("glUseProgram")(p);
  for (int i = 0; i < times; ++i) gl<PFNGLDRAWARRAYSPROC>("glDrawArrays")(GL_TRIANGLES, 0, 3);
  gl<PFNGLUSEPROGRAMPROC>("glUseProgram")(0);
  gl<PFNGLDELETEPROGRAMPROC>("glDeleteProgram")(p);
  check_gl("drawing");
}
constexpr char kVertex[] = R"(#version 300 es
flat out int view;
void main() { view = 0; gl_Position = vec4(gl_VertexID == 1 ? 3 : -1, gl_VertexID == 2 ? 3 : -1, 0, 1); })";
constexpr char kMultiviewVertex[] = R"(#version 300 es
#extension GL_OVR_multiview2 : require
layout(num_views = 2) in;
flat out int view;
void main() { view = int(gl_ViewID_OVR); gl_Position = vec4(gl_VertexID == 1 ? 3 : -1, gl_VertexID == 2 ? 3 : -1, 0, 1); })";
// kColours: the quarter's number, and for the second eye the colour that is missing in the first one's; then two of its own
constexpr char kFragment[] = R"(#version 300 es
precision highp float;
flat in int view;
out vec4 colour;
void main() {
  int q = (gl_FragCoord.x < 608.0 ? 0 : 1) + (gl_FragCoord.y < 672.0 ? 0 : 2);
  vec3 left = q == 0 ? vec3(1, 0, 0) : q == 1 ? vec3(0, 1, 0) : q == 2 ? vec3(0, 0, 1) : vec3(1, 1, 0);
  vec3 right = q == 0 ? vec3(0, 1, 1) : q == 1 ? vec3(1, 0, 1) : q == 2 ? vec3(1) : vec3(0);
  colour = vec4(view == 0 ? left : right, 1);
})";
constexpr char kStripes[] = R"(#version 300 es
precision highp float;
flat in int view;
out vec4 colour;
void main() { colour = vec4(vec3(float(int(gl_FragCoord.x) & 1)), 1); })";

void multiview(int samples) {
  Texture t(2, VK_FORMAT_R8G8B8A8_SRGB);
  if (samples)
    gl<PFNGLFRAMEBUFFERTEXTUREMULTISAMPLEMULTIVIEWOVRPROC>("glFramebufferTextureMultisampleMultiviewOVR")(
        GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, t.name, 0, samples, 0, 2);
  else
    gl<PFNGLFRAMEBUFFERTEXTUREMULTIVIEWOVRPROC>("glFramebufferTextureMultiviewOVR")(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                                                                  t.name, 0, 0, 2);
  t.complete();
  draw(kMultiviewVertex, kFragment);
  compare(*t.storage);
}
void multisampled() {
  Texture t(1, VK_FORMAT_R8G8B8A8_SRGB);
  gl<PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC>("glFramebufferTexture2DMultisampleEXT")(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                                                                        GL_TEXTURE_2D, t.name, 0, 4);
  t.complete();
  draw(kVertex, kFragment);
  compare(*t.storage);
}
// Stripes a pixel wide: where the driver draws fewer pixels they blur. How many are left, in the middle of the lens and at the edge.
//
// Drawn as a game draws: with a depth buffer, both cleared, many draws. A lone triangle is a frame that this driver draws straight into
// memory, without the tiles that are what foveation makes smaller (headset, 2026-12-24: every stripe was there, everywhere).
std::string foveated(bool shared, int samples, bool ask_for_tiles = false) {
  Texture t(2, VK_FORMAT_R8G8B8A8_UNORM, shared ? -1 : -2);
  const Fov eye{-.785f, .785f, .785f, -.785f};
  if (const auto e = foveate_now(t.name, 2, -1, 3, {eye, eye}); e != GL_NO_ERROR) stop(std::format("GL error {:#x} setting it", e));
  GLint has = 0, points = 0;
  const auto ask = gl<PFNGLGETTEXPARAMETERIVPROC>("glGetTexParameteriv");
  ask(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_FOVEATED_FEATURE_QUERY_QCOM, &has);
  ask(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_FOVEATED_NUM_FOCAL_POINTS_QUERY_QCOM, &points);
  gl_error();
  struct Depth {
    GLuint name = 0;
    ~Depth() {
      if (name) reinterpret_cast<PFNGLDELETETEXTURESPROC>(proc("glDeleteTextures"))(1, &name);
    }
  } depth;
  gl<PFNGLGENTEXTURESPROC>("glGenTextures")(1, &depth.name);
  gl<PFNGLBINDTEXTUREPROC>("glBindTexture")(GL_TEXTURE_2D_ARRAY, depth.name);
  gl<PFNGLTEXSTORAGE3DPROC>("glTexStorage3D")(GL_TEXTURE_2D_ARRAY, 1, GL_DEPTH_COMPONENT24, kWidth, kHeight, 2);
  for (auto [point, name] : {std::pair{GLenum(GL_COLOR_ATTACHMENT0), t.name}, std::pair{GLenum(GL_DEPTH_ATTACHMENT), depth.name}})
    if (samples > 1)
      gl<PFNGLFRAMEBUFFERTEXTUREMULTISAMPLEMULTIVIEWOVRPROC>("glFramebufferTextureMultisampleMultiviewOVR")(GL_DRAW_FRAMEBUFFER, point, name, 0,
                                                                                                           samples, 0, 2);
    else
      gl<PFNGLFRAMEBUFFERTEXTUREMULTIVIEWOVRPROC>("glFramebufferTextureMultiviewOVR")(GL_DRAW_FRAMEBUFFER, point, name, 0, 0, 2);
  t.complete();
  const auto hint = gl<PFNGLHINTPROC>("glHint");
  if (ask_for_tiles) {
    hint(GL_BINNING_CONTROL_HINT_QCOM, GL_GPU_OPTIMIZED_QCOM);
    check_gl("GL_BINNING_CONTROL_HINT_QCOM");
  }
  gl<PFNGLENABLEPROC>("glEnable")(GL_DEPTH_TEST);
  gl<PFNGLDEPTHFUNCPROC>("glDepthFunc")(GL_LEQUAL);
  gl<PFNGLCLEARCOLORPROC>("glClearColor")(0, 0, 0, 1);
  gl<PFNGLCLEARPROC>("glClear")(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  draw(kMultiviewVertex, kStripes, 40);
  gl<PFNGLDISABLEPROC>("glDisable")(GL_DEPTH_TEST);
  if (ask_for_tiles) hint(GL_BINNING_CONTROL_HINT_QCOM, GL_DONT_CARE);
  std::vector<std::uint8_t> row(kWidth * 4);
  if (shared) {
    std::vector<VkBufferImageCopy> pieces(1);
    pieces[0].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 1};
    pieces[0].imageOffset = {0, kHeight / 2, 0};
    pieces[0].imageExtent = {kWidth, 1, 1};
    Buffer seen(row.size());
    read(*t.storage, t.storage->image, pieces, seen);
    std::memcpy(row.data(), seen.bytes, row.size());
  } else {
    GLuint other = 0;
    gl<PFNGLGENFRAMEBUFFERSPROC>("glGenFramebuffers")(1, &other);
    gl<PFNGLBINDFRAMEBUFFERPROC>("glBindFramebuffer")(GL_FRAMEBUFFER, other);
    t.attach(1);
    gl<PFNGLREADPIXELSPROC>("glReadPixels")(0, kHeight / 2, kWidth, 1, GL_RGBA, GL_UNSIGNED_BYTE, row.data());
    gl<PFNGLDELETEFRAMEBUFFERSPROC>("glDeleteFramebuffers")(1, &other);
    check_gl("glReadPixels");
  }
  const int middle = stripes_left(row.data() + (kWidth / 2 - 64) * 4, 128), edge = stripes_left(row.data() + 4 * 4, 64);
  const auto text = std::format("{} % of the stripes in the middle, {} % at the edge (features {:#x}, focal points {})", middle, edge, has, points);
  if (middle <= 95 || edge >= 60) stop("it is not foveated: " + text);
  return text;
}

// --- a frame's cost: both layers drawn at once, the copy to SteamVR's image, all of it done
double frame_ms(VkImage to, int way = -1) {
  Texture t(2, VK_FORMAT_R8G8B8A8_SRGB, way);
  gl<PFNGLFRAMEBUFFERTEXTUREMULTIVIEWOVRPROC>("glFramebufferTextureMultiviewOVR")(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, t.name,
                                                                                0, 0, 2);
  t.complete();
  const GLuint p = make_program(kMultiviewVertex, kFragment);
  gl<PFNGLUSEPROGRAMPROC>("glUseProgram")(p);
  constexpr int kFrames = 30;
  const auto begin = Clock::now();
  for (int i = 0; i < kFrames; ++i) {
    for (int j = 0; j < 4; ++j) gl<PFNGLDRAWARRAYSPROC>("glDrawArrays")(GL_TRIANGLES, 0, 3);
    std::string why;
    if (!copy(*t.storage, false, to, VK_FORMAT_R8G8B8A8_SRGB, {kWidth, kHeight}, 1, true, &why)) stop(why);
  }
  finish();
  const double ms = ms_since(begin) / kFrames;
  gl<PFNGLUSEPROGRAMPROC>("glUseProgram")(0);
  gl<PFNGLDELETEPROGRAMPROC>("glDeleteProgram")(p);
  check_gl("drawing frames");
  return ms;
}
struct Image {  // as SteamVR's
  VkImage image{};
  VkDeviceMemory memory{};
  Image(VkFormat format, std::uint32_t size_x, std::uint32_t size_y, VkSampleCountFlagBits samples, VkImageUsageFlags usage) {
    const auto device = gpu_device_state().device;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {size_x, size_y, 1};
    info.mipLevels = 1;
    info.arrayLayers = 2;
    info.samples = samples;
    info.usage = usage;
    check(vk.CreateImage(device, &info, nullptr, &image), "vkCreateImage");
    const VkImageMemoryRequirementsInfo2 of{VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, nullptr, image};
    VkMemoryRequirements2 need{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    vk.GetImageMemoryRequirements2(device, &of, &need);
    const VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, need.memoryRequirements.size,
                                          vk.type(need.memoryRequirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    check(vk.AllocateMemory(device, &allocation, nullptr, &memory), "vkAllocateMemory");
    check(vk.BindImageMemory(device, image, memory, 0), "vkBindImageMemory");
  }
  Image(const Image&) = delete;
  ~Image() {
    if (image) forget_images(&image, 1);
    if (image) vk.DestroyImage(gpu_device_state().device, image, nullptr);
    if (memory) vk.FreeMemory(gpu_device_state().device, memory, nullptr);
  }
};

// A copy as it goes to SteamVR, made in one way. Every quarter is where it should be, and a grey as light as it should be.
constexpr std::uint32_t kLarge = 1641, kSmall = 1427;  // QuakeQuest's eye, and what SteamVR's was made as
void copied(int way, VkFormat format, bool converted, bool turned, bool scaled, std::uint32_t layers) {
  Texture t(layers, format, -1, layers > 1 ? kWidth : kLarge, layers > 1 ? kHeight : kLarge);
  const VkExtent2D size = !scaled ? VkExtent2D{t.width, t.height} : layers > 1 ? VkExtent2D{kWidth * 3 / 4, kHeight * 3 / 4} : VkExtent2D{kSmall, kSmall};
  Image to(VK_FORMAT_R8G8B8A8_SRGB, size.width, size.height, VK_SAMPLE_COUNT_1_BIT,
           VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
  std::vector<VkBufferImageCopy> places;
  for (std::uint32_t layer = 0; layer < layers; ++layer)
    for (int q = 0; q < 4; ++q) {
      VkBufferImageCopy r{};
      r.bufferOffset = places.size() * 4;
      r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
      r.imageOffset = {std::int32_t(size.width) * (1 + q % 2 * 2) / 4, std::int32_t(size.height) * (1 + q / 2 * 2) / 4, 0};
      r.imageExtent = {1, 1, 1};
      places.push_back(r);
    }
  Buffer seen(places.size() * 4);
  const auto arrives = [&] {
    copy_by(way, *t.storage, !converted, {to.image, VK_FORMAT_R8G8B8A8_SRGB, size}, turned);
    submit([&](VkCommandBuffer c) {
      barrier(c, to.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 1, layers);
      vk.CmdCopyImageToBuffer(c, to.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, seen.buffer, std::uint32_t(places.size()), places.data());
      to_host(c);
    }, false, true);
  };
  clear_quarters(t, layers);
  arrives();
  for (std::size_t i = 0; i < places.size(); ++i) {
    const auto* c = kColours[i / 4][turned ? i % 4 ^ 2 : i % 4];
    const auto* p = seen.bytes + i * 4;
    if (std::memcmp(p, c, 3))
      stop(std::format("layer {} quarter {}: {:02x}{:02x}{:02x} for {:02x}{:02x}{:02x}", i / 4, i % 4, p[0], p[1], p[2], c[0], c[1], c[2]));
  }
  for (std::uint32_t layer = 0; layer < layers; ++layer) {
    t.attach(layer);
    gl<PFNGLCLEARCOLORPROC>("glClearColor")(64 / 255.f, 128 / 255.f, 0, 1);
    gl<PFNGLCLEARPROC>("glClear")(GL_COLOR_BUFFER_BIT);
  }
  arrives();
  // (into an sRGB8 texture OpenGL writes 64 and 128 as 137 and 188 itself)
  const bool lighter = converted || format == VK_FORMAT_R8G8B8A8_SRGB;
  const int red = lighter ? 137 : 64, green = lighter ? 188 : 128;
  for (std::size_t i = 0; i < places.size(); i += 4)
    if (const auto* p = seen.bytes + i * 4; std::abs(p[0] - red) > 3 || std::abs(p[1] - green) > 3 || p[2])
      stop(std::format("a grey of {} {} 0 is {} {} {}", red, green, p[0], p[1], p[2]));
}
// Each kind of copy, and the first way that is right. all: the others too.
void find_copying(Found& found, bool all) {
  constexpr const char* kNames[] = {"a pass", "vkCmdBlitImage", "glBlitFramebuffer", "drawn by OpenGL"};
  for (std::size_t kind = 0; kind < found.copying.size(); ++kind) {
    auto& right = found.copying[kind];
    right = -1;
    std::string text;
    for (int way = 0; way < kCopyWays; ++way) {
      if (right >= 0 && !all) break;
      const auto begin = Clock::now();
      const char* at = "";
      try {
        for (auto format : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB}) {
          at = format == VK_FORMAT_R8G8B8A8_SRGB ? " (from sRGB8)" : "";
          if (!(kind & 1) || format == VK_FORMAT_R8G8B8A8_UNORM) copied(way, format, kind & 1, kind & 2, kind & 4, kind & 8 ? 2 : 1);
        }
        if (right < 0) right = way;
        text += std::format("; {}: ok, {:.0f} ms", kNames[way], ms_since(begin));
      } catch (const std::exception& e) {
        text += std::format("; {}: NOT ok{}, {}", kNames[way], at, e.what());
      }
      gl_error();
    }
    step(std::format("into SteamVR's picture, RGBA8 {}{}{}{}{}", kind & 1 ? "made sRGB" : "taken for sRGB", kind & 2 ? ", turned over" : "",
                     kind & 4 ? ", smaller" : "", kind & 8 ? ", two layers" : "", text));
  }
  copying = found.copying;
}

// --- a Vulkan game's eyes: two views in one pass, four samples, resolved as the pass ends. `drawn`: with a triangle, or cleared alone.
std::string vulkan_eyes(bool drawn, VkSampleCountFlagBits samples) {
  const auto device = gpu_device_state().device;
#define NEED(name)                                                                     \
  const auto name = reinterpret_cast<PFN_##name>(device_call(#name)); \
  if (!name) stop(#name " is missing");
  NEED(vkCreateImageView) NEED(vkDestroyImageView) NEED(vkCreateRenderPass) NEED(vkDestroyRenderPass) NEED(vkCreateFramebuffer)
  NEED(vkDestroyFramebuffer) NEED(vkCreateShaderModule) NEED(vkDestroyShaderModule) NEED(vkCreatePipelineLayout)
  NEED(vkDestroyPipelineLayout) NEED(vkCreateGraphicsPipelines) NEED(vkDestroyPipeline) NEED(vkCmdBeginRenderPass)
  NEED(vkCmdEndRenderPass) NEED(vkCmdBindPipeline) NEED(vkCmdDraw)
#undef NEED
  constexpr std::uint32_t size = 256;
  constexpr auto format = VK_FORMAT_R8G8B8A8_UNORM;
  const bool resolves = samples != VK_SAMPLE_COUNT_1_BIT;
  Image many(format, size, size, samples, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (resolves ? 0 : VK_IMAGE_USAGE_TRANSFER_SRC_BIT));
  std::unique_ptr<Image> single;
  if (resolves)
    single = std::make_unique<Image>(format, size, size, VK_SAMPLE_COUNT_1_BIT,
                                      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
  const VkImage result = resolves ? single->image : many.image;
  std::array<VkImageView, 2> views{};
  std::array<VkAttachmentDescription, 2> attachments{};
  const std::uint32_t count = resolves ? 2 : 1;
  for (std::uint32_t i = 0; i < count; ++i) {
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = i ? single->image : many.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    view.format = format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2};
    check(vkCreateImageView(device, &view, nullptr, &views[i]), "vkCreateImageView");
    auto& a = attachments[i];
    a.format = format;
    a.samples = i ? VK_SAMPLE_COUNT_1_BIT : samples;
    a.loadOp = i ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_CLEAR;
    a.storeOp = i + 1 == count ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.finalLayout = i + 1 == count ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  }
  const VkAttachmentReference colour{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, resolved{1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription subpass{};
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &colour;
  subpass.pResolveAttachments = resolves ? &resolved : nullptr;
  const VkSubpassDependency after{0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0};
  const std::uint32_t both = 3;
  VkRenderPassMultiviewCreateInfo multi{VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO};
  multi.subpassCount = 1;
  multi.pViewMasks = &both;
  const VkRenderPassCreateInfo pass_info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, &multi, 0, count, attachments.data(), 1, &subpass, 1,
                                         &after};
  VkRenderPass pass{};
  check(vkCreateRenderPass(device, &pass_info, nullptr, &pass), "vkCreateRenderPass");
  const VkFramebufferCreateInfo frame_info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0, pass, count, views.data(), size, size, 1};
  VkFramebuffer frame{};
  check(vkCreateFramebuffer(device, &frame_info, nullptr, &frame), "vkCreateFramebuffer");
  VkPipeline pipeline{};
  VkPipelineLayout layout{};
  if (drawn) {
    std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
    for (int i = 0; i < 2; ++i) {
      VkShaderModuleCreateInfo code{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
      code.codeSize = i ? sizeof(native_check_frag) : sizeof(native_check_vert);
      code.pCode = i ? native_check_frag : native_check_vert;
      stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
      stages[i].pName = "main";
      check(vkCreateShaderModule(device, &code, nullptr, &stages[i].module), "vkCreateShaderModule");
    }
    VkPipelineLayoutCreateInfo empty{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    check(vkCreatePipelineLayout(device, &empty, nullptr, &layout), "vkCreatePipelineLayout");
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    const VkViewport port{0, 0, float(size), float(size), 0, 1};
    const VkRect2D whole{{0, 0}, {size, size}};
    const VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, &port, 1, &whole};
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = samples;
    VkPipelineColorBlendAttachmentState write{};
    write.colorWriteMask = 15;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = 1;
    blend.pAttachments = &write;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.stageCount = 2;
    info.pStages = stages.data();
    info.pVertexInputState = &input;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pColorBlendState = &blend;
    info.layout = layout;
    info.renderPass = pass;
    check(vkCreateGraphicsPipelines(device, {}, 1, &info, nullptr, &pipeline), "vkCreateGraphicsPipelines");
    for (auto& s : stages) vkDestroyShaderModule(device, s.module, nullptr);
  }
  Buffer seen(8);
  submit([&](VkCommandBuffer c) {
    VkClearValue clear{};
    clear.color = {{0, 0, 1, 1}};
    const VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, nullptr, pass, frame, {{0, 0}, {size, size}}, 1, &clear};
    vkCmdBeginRenderPass(c, &begin, VK_SUBPASS_CONTENTS_INLINE);
    if (drawn) {
      vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
      vkCmdDraw(c, 3, 1, 0, 0);
    }
    vkCmdEndRenderPass(c);
    std::array<VkBufferImageCopy, 2> places{};
    for (std::uint32_t i = 0; i < 2; ++i) {
      places[i].bufferOffset = i * 4;
      places[i].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, i, 1};
      places[i].imageOffset = {size / 2, size / 2, 0};
      places[i].imageExtent = {1, 1, 1};
    }
    vk.CmdCopyImageToBuffer(c, result, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, seen.buffer, 2, places.data());
    to_host(c);
  }, false, true);
  if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
  if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
  vkDestroyFramebuffer(device, frame, nullptr);
  vkDestroyRenderPass(device, pass, nullptr);
  for (auto v : views)
    if (v) vkDestroyImageView(device, v, nullptr);
  const std::uint8_t blue[4]{0, 0, 255, 255}, red[4]{255, 0, 0, 255}, green[4]{0, 255, 0, 255};
  const auto *left = seen.bytes, *right = seen.bytes + 4;
  if (!std::memcmp(left, drawn ? red : blue, 4) && !std::memcmp(right, drawn ? green : blue, 4)) return "both views right";
  stop(std::format("left {:02x}{:02x}{:02x}, right {:02x}{:02x}{:02x} for {}", left[0], left[1], left[2], right[0], right[1],
                   right[2], drawn ? "ff0000 and 00ff00" : "0000ff"));
}

// A line for a check, whatever becomes of it.
template <class F>
bool line(const std::string& what, F&& f) {
  try {
    const auto begin = Clock::now();
    const std::string more = f();
    step(std::format("ok      {}{}{} ({:.0f} ms)", what, more.empty() ? "" : ": ", more, ms_since(begin)));
    return true;
  } catch (const std::exception& e) {
    step(std::format("NOT ok  {}: {}", what, e.what()));
    return false;
  }
}
}  // namespace

void check_shortly() { exchange(VK_FORMAT_R8G8B8A8_SRGB, sharing[4] < 0 ? 1 : 2); }

namespace {
constexpr std::pair<VkFormat, const char*> kFormats[] = {{VK_FORMAT_R8G8B8A8_SRGB, "sRGB8"}, {VK_FORMAT_R8G8B8A8_UNORM, "RGBA8"},
                                                        {VK_FORMAT_R16G16B16A16_SFLOAT, "RGBA16F"}, {VK_FORMAT_A2B10G10R10_UNORM_PACK32, "RGB10_A2"}};
// The ways to share, each with all formats and one and two layers; for each the first that is right.
void find_sharing(Found& found, int first, bool all) {
  ways = {false};  // the order that cannot be wrong: what is tried is the memory
  for (int way = std::max(first, 0); way < int(std::size(kSharings)); ++way) {
    if (!all && std::ranges::none_of(found.sharing, [](int w) { return w < 0; })) return;
    step(std::format("way {}: {}", way, kSharings[way].name));
    for (std::size_t f = 0; f < std::size(kFormats); ++f) {
      for (std::uint32_t layers : {1u, 2u}) {
        auto& right = found.sharing[f + (layers > 1 ? 4 : 0)];
        if (line(std::format("  {}, {}", kFormats[f].second, layers > 1 ? "two layers" : "one layer"),
                 [&] { return exchange(kFormats[f].first, layers, way); }) &&
            right < 0)
          right = way;
      }
    }
    if (!all) continue;
    line("  a frame drawn, four full pictures over each other, and copied", [&] {
      Image to(VK_FORMAT_R8G8B8A8_SRGB, kWidth, kHeight, VK_SAMPLE_COUNT_1_BIT,
                VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
      return std::format("{:.2f} ms", frame_ms(to.image, way));
    });
  }
}
// Vulkan games: two views in a pass
void check_vulkan(Found& found, bool all) {
  // Several times: the engine's own check read another result on each of two runs (headset, 2026-12-24)
  const auto times = [](bool drawn, VkSampleCountFlagBits samples) {
    return line(std::format("Vulkan, two views in a pass, {} sample{}, {}, five times", int(samples), samples > 1 ? "s, resolved" : "",
                            drawn ? "drawn" : "cleared alone"),
                [&] {
                  int right = 0;
                  std::string wrong;
                  for (int i = 0; i < 5; ++i) try {
                      vulkan_eyes(drawn, samples);
                      ++right;
                    } catch (const std::exception& e) {
                      wrong = e.what();
                    }
                  if (right < 5) stop(std::format("{} of 5 right; {}", right, wrong));
                  return std::string("both views right");
                });
  };
  found.resolves = times(true, VK_SAMPLE_COUNT_4_BIT) ? Found::every_view : Found::one_view;
  if (!all) return;
  times(false, VK_SAMPLE_COUNT_4_BIT);
  times(true, VK_SAMPLE_COUNT_1_BIT);
  times(false, VK_SAMPLE_COUNT_1_BIT);
}
}  // namespace

void check_everything(Found& found, int first, bool all) {
  const auto none = [](auto&& f) { return [f] { return f(), std::string(); }; };
  found = {};
  check_vulkan(found, all);
  find_sharing(found, first, all);
  sharing = found.sharing;
  if (sharing[0] < 0 || sharing[1] < 0) {
    // (nothing below can be tried, but for what OpenGL does alone)
    if (all) line("foveation, high, on OpenGL's own texture", [] { return foveated(false, 1); });
    stop("Vulkan and OpenGL do not see the same picture in one memory, in any way");
  }
  const std::uint32_t layers = sharing[4] < 0 || sharing[5] < 0 ? 1 : 2;
  line("OpenGL sees what Vulkan writes", none([&] { other_way(layers); }));
  // the order, on the GPU
  ways = {true};
  found.drawn_fd = line("OpenGL's work before Vulkan's, a sync file", none([&] {
    exchange(VK_FORMAT_R8G8B8A8_SRGB, layers);
    if (!ways.drawn_fd) stop("no descriptor");
  }));
  ways = {found.drawn_fd};
  find_copying(found, all);
  // what a game draws with
  found.layered = line("multiview, two layers", none([] { multiview(0); }));
  found.layered &= line("multiview, two layers, 4 samples rendered to the texture", none([] { multiview(4); }));
  found.single = line("4 samples rendered to a texture of one layer", none(multisampled));
  if (all) {
    line("foveation, high, on OpenGL's own texture", [] { return foveated(false, 1); });
    line("foveation, high, on OpenGL's own texture, 4 samples", [] { return foveated(false, 4); });
    line("foveation, high, on OpenGL's own texture, tiles asked for", [] { return foveated(false, 1, true); });
    line("foveation, high, on OpenGL's own texture, 4 samples, tiles asked for", [] { return foveated(false, 4, true); });
    line("foveation, high, on the shared one", [] { return foveated(true, 1); });
  }
  found.foveated = line("foveation, high, on the shared one, 4 samples", [] { return foveated(true, 4); });
  // what a frame costs, by the ways just found: drawn, copied, all of it done
  if (all)
    for (int way = 0; way < kCopyWays; ++way) line(std::format("that frame, copied by way {}", way), [&] {
      Image to(VK_FORMAT_R8G8B8A8_SRGB, kWidth, kHeight, VK_SAMPLE_COUNT_1_BIT,
               VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
      copying.fill(way);
      return std::format("{:.2f} ms", frame_ms(to.image));
    });
  copying = found.copying;
  if (all) line("that frame, by the ways found", [&] {
    Image to(VK_FORMAT_R8G8B8A8_SRGB, kWidth, kHeight, VK_SAMPLE_COUNT_1_BIT,
             VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    return std::format("{:.2f} ms", frame_ms(to.image));
  });
  forget_context();  // the game's may get the same number
  gl_error();
}
}  // namespace venture::gfx::native_gles
