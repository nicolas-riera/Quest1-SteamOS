// A game's picture into SteamVR's image: which driver turns, scales and converts it.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// vkCmdBlitImage does all of it at once, and on this driver not always: QuakeQuest's picture (RGBA8 into SteamVR's sRGB8, turned over,
// smaller) came out black (headset, 2026-12-24), hello_xr's (sRGB8, turned over) right; a flipped blit of ANGLE's had come out grey before
// (docs/steam-gpu.md). So each kind of copy is tried at an engine's first start (native_gles_check.cpp), and where Vulkan's is wrong
// OpenGL makes a picture that needs none of it, in shared memory again, which Vulkan then copies as it is.
#include <algorithm>
#include <vector>

#include "common/log.h"
#include "encore/crash.h"
#include "gfx/native_gles_internal.h"

namespace venture::gfx::native_gles {
std::array<int, 16> copying{};

namespace {
template <class F, class... A>
auto call(const char* name, A... a) {
  return gl<F>(name)(a...);
}
#define GL(type, name, ...) call<PFN##type##PROC>(#name __VA_OPT__(, ) __VA_ARGS__)
GLint get(GLenum what) {
  GLint v = 0;
  GL(GLGETINTEGERV, glGetIntegerv, what, &v);
  return v;
}

// What drawing one triangle over a picture depends on, put back as it was.
class State {
 public:
  explicit State(bool drawing) : drawing_(drawing) {
    static const auto is = gl<PFNGLISENABLEDPROC>("glIsEnabled");
    static const auto disable = gl<PFNGLDISABLEPROC>("glDisable");
    read_ = get(GL_READ_FRAMEBUFFER_BINDING);
    draw_ = get(GL_DRAW_FRAMEBUFFER_BINDING);
    for (std::size_t i = 0; i < std::size(kSwitches); ++i)
      if ((on_[i] = is(kSwitches[i]))) disable(kSwitches[i]);
    if (!drawing) return;
    program_ = get(GL_CURRENT_PROGRAM);
    vertices_ = get(GL_VERTEX_ARRAY_BINDING);
    unit_ = get(GL_ACTIVE_TEXTURE);
    GL(GLACTIVETEXTURE, glActiveTexture, GL_TEXTURE0);
    flat_ = get(GL_TEXTURE_BINDING_2D);
    layered_ = get(GL_TEXTURE_BINDING_2D_ARRAY);
    sampler_ = get(GL_SAMPLER_BINDING);
    GL(GLGETINTEGERV, glGetIntegerv, GL_VIEWPORT, viewport_);
    GL(GLGETBOOLEANV, glGetBooleanv, GL_COLOR_WRITEMASK, mask_);
  }
  ~State() try {
    if (drawing_) {
      GL(GLCOLORMASK, glColorMask, mask_[0], mask_[1], mask_[2], mask_[3]);
      GL(GLVIEWPORT, glViewport, viewport_[0], viewport_[1], viewport_[2], viewport_[3]);
      GL(GLBINDSAMPLER, glBindSampler, 0u, GLuint(sampler_));
      GL(GLBINDTEXTURE, glBindTexture, GL_TEXTURE_2D, GLuint(flat_));
      GL(GLBINDTEXTURE, glBindTexture, GL_TEXTURE_2D_ARRAY, GLuint(layered_));
      GL(GLACTIVETEXTURE, glActiveTexture, GLenum(unit_));
      GL(GLBINDVERTEXARRAY, glBindVertexArray, GLuint(vertices_));
      GL(GLUSEPROGRAM, glUseProgram, GLuint(program_));
    }
    for (std::size_t i = 0; i < std::size(kSwitches); ++i)
      if (on_[i]) GL(GLENABLE, glEnable, kSwitches[i]);
    GL(GLBINDFRAMEBUFFER, glBindFramebuffer, GL_READ_FRAMEBUFFER, GLuint(read_));
    GL(GLBINDFRAMEBUFFER, glBindFramebuffer, GL_DRAW_FRAMEBUFFER, GLuint(draw_));
  } catch (...) {
  }
  State(const State&) = delete;

 private:
  static constexpr GLenum kSwitches[] = {GL_SCISSOR_TEST, GL_RASTERIZER_DISCARD, GL_DEPTH_TEST, GL_STENCIL_TEST, GL_CULL_FACE,
                                         GL_BLEND, GL_SAMPLE_ALPHA_TO_COVERAGE, GL_SAMPLE_COVERAGE, GL_SAMPLE_MASK};
  bool drawing_;
  GLboolean on_[std::size(kSwitches)]{}, mask_[4]{};
  GLint read_ = 0, draw_ = 0, program_ = 0, vertices_ = 0, unit_ = 0, flat_ = 0, layered_ = 0, sampler_ = 0, viewport_[4]{};
};

constexpr char kVertex[] = R"(#version 300 es
uniform highp vec2 rows;
out highp vec2 at;
void main() {
  vec2 p = vec2(gl_VertexID == 1 ? 2 : 0, gl_VertexID == 2 ? 2 : 0);
  at = vec2(p.x, mix(rows.x, rows.y, p.y));
  gl_Position = vec4(p * 2.0 - 1.0, 0, 1);
})";
constexpr char kFlat[] = R"(#version 300 es
uniform mediump sampler2D picture;
in highp vec2 at;
out mediump vec4 colour;
void main() { colour = texture(picture, at); })";
constexpr char kLayered[] = R"(#version 300 es
uniform mediump sampler2DArray picture;
uniform highp float layer;
in highp vec2 at;
out mediump vec4 colour;
void main() { colour = texture(picture, vec3(at, layer)); })";

// The programs and the pictures between, of one context. Never more than a few: a game has one or two sizes of eye.
struct Kit {
  EGLContext context{};
  GLuint programs[2]{}, vertices = 0, sampler = 0;
  struct Between {
    Shape shape;
    std::array<std::shared_ptr<Storage>, 2> pictures;  // in turn: the two eyes do not wait for each other
    std::size_t next = 0;
  };
  std::vector<Between> between;
};
std::vector<Kit>& kits() {
  static auto* all = new std::vector<Kit>;  // (the process ends before the device's objects are asked for)
  return *all;
}
Kit& kit() {
  static const auto current = gl<PFNEGLGETCURRENTCONTEXTPROC>("eglGetCurrentContext");
  const auto context = current();
  for (auto& k : kits())
    if (k.context == context) return k;
  kits().push_back({context});
  return kits().back();
}
void attach(GLenum point, GLuint name, GLenum target, std::uint32_t layer) {
  if (target == GL_TEXTURE_2D_ARRAY)
    GL(GLFRAMEBUFFERTEXTURELAYER, glFramebufferTextureLayer, point, GL_COLOR_ATTACHMENT0, name, 0, GLint(layer));
  else
    GL(GLFRAMEBUFFERTEXTURE2D, glFramebufferTexture2D, point, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, name, 0);
}
}  // namespace

void forget_context() {
  static const auto current = gl<PFNEGLGETCURRENTCONTEXTPROC>("eglGetCurrentContext");
  forget_context(current());
}
void forget_context(EGLContext context) {
  std::lock_guard queue(gpu_device_state().queue_lock);
  std::erase_if(kits(), [&](const Kit& k) { return k.context == context; });  // its names go with it
}

void redraw(int way, GLuint name, GLenum target, const Shape& shape, std::uint32_t layer, const Storage& to, bool turned) {
  const encore::Doing now(way == kDrawn ? "OpenGL draws a picture for SteamVR" : "OpenGL's glBlitFramebuffer for SteamVR");
  gl_error();
  const State state(way == kDrawn);
  struct Framebuffers {
    GLuint of[2]{};
    Framebuffers() { GL(GLGENFRAMEBUFFERS, glGenFramebuffers, 2, of); }
    ~Framebuffers() { GL(GLDELETEFRAMEBUFFERS, glDeleteFramebuffers, 2, of); }
  } framebuffers;
  GL(GLBINDFRAMEBUFFER, glBindFramebuffer, GL_DRAW_FRAMEBUFFER, framebuffers.of[1]);
  attach(GL_DRAW_FRAMEBUFFER, to.texture, to.target, 0);
  const auto w = GLint(shape.width), h = GLint(shape.height), to_w = GLint(to.shape.width), to_h = GLint(to.shape.height);
  const bool scaled = w != to_w || h != to_h;
  if (way != kDrawn) {
    GL(GLBINDFRAMEBUFFER, glBindFramebuffer, GL_READ_FRAMEBUFFER, framebuffers.of[0]);
    attach(GL_READ_FRAMEBUFFER, name, target, layer);
    GL(GLBLITFRAMEBUFFER, glBlitFramebuffer, 0, 0, w, h, 0, turned ? to_h : 0, to_w, turned ? 0 : to_h, GL_COLOR_BUFFER_BIT,
       scaled ? GL_LINEAR : GL_NEAREST);
    check_gl("glBlitFramebuffer");
    return;
  }
  auto& k = kit();
  const bool layered = target == GL_TEXTURE_2D_ARRAY;
  auto& program = k.programs[layered];
  if (!program) program = make_program(kVertex, layered ? kLayered : kFlat);
  if (!k.vertices) GL(GLGENVERTEXARRAYS, glGenVertexArrays, 1, &k.vertices);
  if (!k.sampler) {
    GL(GLGENSAMPLERS, glGenSamplers, 1, &k.sampler);
    for (auto [what, value] : {std::pair{GL_TEXTURE_MIN_FILTER, GL_LINEAR}, std::pair{GL_TEXTURE_MAG_FILTER, GL_LINEAR},
                               std::pair{GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE}, std::pair{GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE}})
      GL(GLSAMPLERPARAMETERI, glSamplerParameteri, k.sampler, GLenum(what), GLint(value));
  }
  GL(GLUSEPROGRAM, glUseProgram, program);
  GL(GLUNIFORM1I, glUniform1i, GL(GLGETUNIFORMLOCATION, glGetUniformLocation, program, "picture"), 0);
  GL(GLUNIFORM2F, glUniform2f, GL(GLGETUNIFORMLOCATION, glGetUniformLocation, program, "rows"), turned ? 1.f : 0.f, turned ? 0.f : 1.f);
  if (layered) GL(GLUNIFORM1F, glUniform1f, GL(GLGETUNIFORMLOCATION, glGetUniformLocation, program, "layer"), GLfloat(layer));
  GL(GLBINDVERTEXARRAY, glBindVertexArray, k.vertices);
  GL(GLBINDTEXTURE, glBindTexture, target, name);
  GL(GLBINDSAMPLER, glBindSampler, 0u, k.sampler);
  GL(GLVIEWPORT, glViewport, 0, 0, to_w, to_h);
  GL(GLCOLORMASK, glColorMask, GLboolean(GL_TRUE), GLboolean(GL_TRUE), GLboolean(GL_TRUE), GLboolean(GL_TRUE));
  GL(GLDRAWARRAYS, glDrawArrays, GL_TRIANGLES, 0, 3);
  check_gl("drawing a picture for SteamVR");
}

namespace {
const Storage& between(const Shape& shape) {
  auto& all = kit().between;
  auto it = std::ranges::find_if(all, [&](const auto& b) {
    return b.shape.width == shape.width && b.shape.height == shape.height && b.shape.format == shape.format;
  });
  if (it == all.end()) {
    while (all.size() >= 4) {  // the game changed its size again and again
      for (auto& s : all.front().pictures)
        if (s) GL(GLDELETETEXTURES, glDeleteTextures, 1, &s->texture);
      all.erase(all.begin());
    }
    all.push_back({shape, {}, 0});
    it = all.end() - 1;
  }
  auto& picture = it->pictures[it->next++ % it->pictures.size()];
  if (!picture) {
    const auto before = get(GL_TEXTURE_BINDING_2D);
    GLuint name = 0;
    GL(GLGENTEXTURES, glGenTextures, 1, &name);
    GL(GLBINDTEXTURE, glBindTexture, GL_TEXTURE_2D, name);
    try {
      picture = allocate_in(way_for(shape), GL_TEXTURE_2D, shape);
      picture->texture = name;
    } catch (...) {
      GL(GLBINDTEXTURE, glBindTexture, GL_TEXTURE_2D, GLuint(before));
      GL(GLDELETETEXTURES, glDeleteTextures, 1, &name);
      throw;
    }
    GL(GLBINDTEXTURE, glBindTexture, GL_TEXTURE_2D, GLuint(before));
  }
  return *picture;
}
// Vulkan's part. `look`, of `drawn`: what is read on the way.
void blit(const Storage& from, bool as_srgb, VkImage to, VkExtent2D size, std::uint32_t levels, bool turned, std::uint32_t to_layer, Look* look,
          const Storage& drawn) {
  const bool ours = &from != &drawn;  // a picture between, which redraw's caller looks after
  const encore::Doing now("Vulkan's copy into SteamVR's image");
  const auto& shape = from.shape;
  const auto source = as_srgb && from.srgb ? from.srgb : from.image;
  // drawn over every frame? A picture that was copied in the frame before, or never, may be; then its copy is waited for now
  const auto frame = frame_now();
  const bool waits = !from.copy || frame - from.copied_in <= 1;
  from.copied_in = frame;
  from.copy = submit([&](VkCommandBuffer c) {
    if (look) {
      take(c, drawn, drawn.image);
      look->shared(c, drawn.image);
      give(c, drawn, drawn.image);
    }
    take(c, from, source);
    auto layout = VK_IMAGE_LAYOUT_UNDEFINED;
    const auto becomes = [&](VkImageLayout next) {
      barrier(c, to, layout, next, levels, shape.layers, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, to_layer);
      layout = next;
    };
    becomes(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    std::vector<VkImageBlit> regions(levels);
    for (std::uint32_t level = 0; level < levels; ++level) {
      const auto side = [&](std::uint32_t n) { return std::int32_t(std::max(1u, n >> level)); };
      auto& r = regions[level];
      r.srcSubresource = r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, shape.layers};
      r.dstSubresource.baseArrayLayer = to_layer;
      r.srcOffsets[0] = {0, turned ? side(shape.height) : 0, 0};
      r.srcOffsets[1] = {side(shape.width), turned ? 0 : side(shape.height), 1};
      r.dstOffsets[1] = {side(size.width), side(size.height), 1};
    }
    const bool scaled = size.width != shape.width || size.height != shape.height;
    vk.CmdBlitImage(c, source, VK_IMAGE_LAYOUT_GENERAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, levels, regions.data(),
                    scaled ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    if (look) {
      becomes(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
      look->steamvr(c, to, size, to_layer + shape.layers - drawn.shape.layers);
    }
    becomes(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    give(c, from, source);
  }, true, waits && !ours);
}
}  // namespace

void copy_by(int way, const Storage& from, bool as_srgb, const Target& to, bool turned, Look* look) {
  settle_older_frames();
  const auto seen = as_srgb && from.srgb ? VK_FORMAT_R8G8B8A8_SRGB : from.shape.format;
  // what OpenGL makes has SteamVR's format, or the game's if only the bytes go on
  const auto format = seen == to.format ? from.shape.format : to.format;
  if (way == kVulkan || to.levels > 1 || way_for({1, 1, 1, 1, format}) < 0)
    return blit(from, as_srgb, to.image, to.size, to.levels, turned, to.layer, look, from);
  for (std::uint32_t layer = 0; layer < from.shape.layers; ++layer) {
    const Shape shape{to.size.width, to.size.height, 1, 1, format};
    const auto& ready = between(shape);
    settle(ready.copy);
    redraw(way, from.texture, from.target, from.shape, layer, ready, turned);
    const bool last = layer + 1 == from.shape.layers;
    blit(ready, seen == to.format && as_srgb, to.image, to.size, 1, false, to.layer + layer, last ? look : nullptr, from);
  }
}
}  // namespace venture::gfx::native_gles
