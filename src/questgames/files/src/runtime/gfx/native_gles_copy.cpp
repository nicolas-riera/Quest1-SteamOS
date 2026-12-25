// A game's picture into SteamVR's image: which driver turns, scales and converts it.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// vkCmdBlitImage does all of it at once, but on this driver a blit that turns a picture over draws nothing: QuakeQuest was black (headset,
// 2026-12-24; ANGLE's had come out grey before, docs/steam-gpu.md). A pass of our own does it (native_gles_pass.cpp). Each kind of
// copy is tried at an engine's first start (native_gles_check.cpp), and if the pass is wrong the next way is taken, down to a picture
// that OpenGL makes as SteamVR wants it, in shared memory again, whose bytes Vulkan then copies.
#include <algorithm>
#include <mutex>
#include <utility>
#include <vector>

#include "common/log.h"
#include "encore/crash.h"
#include "gfx/native_gles_internal.h"
#include "gfx/native_gles_rules.h"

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
// The frame whose end needs the copy that is made now (needed_at): this one, when the game drew over the picture in each frame or it was
// never seen before. Then its copy is waited for now.
std::uint64_t needed(const Storage& from) {
  const auto frame = frame_now();
  if (from.copy) from.apart = shortest(from.apart, frame - from.copied_in);
  from.copied_in = frame;
  return needed_at(frame, from.apart);
}
VkFormat seen_as(const Storage& from, bool as_srgb) { return as_srgb && from.srgb ? VK_FORMAT_R8G8B8A8_SRGB : from.shape.format; }

void look_before(VkCommandBuffer c, Look* look, const Storage& drawn) {
  if (!look) return;
  take(c, drawn, drawn.image);
  look->shared(c, drawn.image);
  give(c, drawn, drawn.image);
}
void look_after(VkCommandBuffer c, Look* look, const Target& to, std::uint32_t layers, std::uint32_t all, VkImageLayout layout) {
  if (!look) return;
  barrier(c, to.image, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 1, layers, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, to.layer);
  look->steamvr(c, to.image, to.size, to.layer + layers - all);
  barrier(c, to.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout, 1, layers, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, to.layer);
}

// --- vkCmdBlitImage, and vkCmdCopyImage for a picture that needs neither turning nor another size, nor a view of its bytes
void transfer(const Storage& from, bool as_srgb, const Target& to, bool turned, bool plain, Look* look, const Storage& drawn) {
  const bool ours = &from != &drawn;  // a picture between, which redraw's caller looks after
  const encore::Doing now("Vulkan's copy into SteamVR's image");
  const auto& shape = from.shape;
  const auto source = !plain && as_srgb && from.srgb ? from.srgb : from.image;
  const auto due = needed(from);
  from.copy = submit([&](VkCommandBuffer c) {
    look_before(c, look, drawn);
    take(c, from, source);
    const auto becomes = [&](VkImageLayout before, VkImageLayout next) {
      barrier(c, to.image, before, next, to.levels, shape.layers, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, to.layer);
    };
    becomes(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    if (plain) {
      VkImageCopy all{};
      all.srcSubresource = all.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, shape.layers};
      all.dstSubresource.baseArrayLayer = to.layer;
      all.extent = {shape.width, shape.height, 1};
      vk.CmdCopyImage(c, source, VK_IMAGE_LAYOUT_GENERAL, to.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &all);
    } else {
      std::vector<VkImageBlit> regions(to.levels);
      for (std::uint32_t level = 0; level < to.levels; ++level) {
        const auto side = [&](std::uint32_t n) { return std::int32_t(std::max(1u, n >> level)); };
        auto& r = regions[level];
        r.srcSubresource = r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, shape.layers};
        r.dstSubresource.baseArrayLayer = to.layer;
        r.srcOffsets[0] = {0, turned ? side(shape.height) : 0, 0};
        r.srcOffsets[1] = {side(shape.width), turned ? 0 : side(shape.height), 1};
        r.dstOffsets[1] = {side(to.size.width), side(to.size.height), 1};
      }
      const bool scaled = to.size.width != shape.width || to.size.height != shape.height;
      vk.CmdBlitImage(c, source, VK_IMAGE_LAYOUT_GENERAL, to.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, to.levels, regions.data(),
                      scaled ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
    }
    becomes(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    look_after(c, look, to, shape.layers, drawn.shape.layers, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    give(c, from, source);
  }, true, due <= frame_now() && !ours, due);
}

// --- the pass, for one picture or for a frame's
struct Waiting {
  Job job;
  std::unique_ptr<Look> look;
};
bool gathering = false;
std::vector<Waiting> gathered;  // (under the queue's lock)

void carry(const Job* jobs, Look* const* looks, std::size_t count) {
  const encore::Doing now("Vulkan's pass into SteamVR's images");
  auto due = ~std::uint64_t(0);
  for (std::size_t i = 0; i < count; ++i) due = std::min(due, needed(*jobs[i].from));
  const auto number = submit([&](VkCommandBuffer c) {
    for (std::size_t i = 0; i < count; ++i) look_before(c, looks[i], *jobs[i].from);
    record_pass(c, jobs, count);
    for (std::size_t i = 0; i < count; ++i)
      look_after(c, looks[i], jobs[i].to, jobs[i].layers, jobs[i].layers, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  }, true, due <= frame_now(), due);
  for (std::size_t i = 0; i < count; ++i) jobs[i].from->copy = number;
}
}  // namespace

void begin_batch() {
  std::lock_guard queue(gpu_device_state().queue_lock);
  gathered.clear();
  gathering = true;
}
bool end_batch(std::string* error) {
  std::lock_guard queue(gpu_device_state().queue_lock);
  gathering = false;
  const auto all = std::exchange(gathered, {});
  if (all.empty()) return true;
  try {
    std::vector<Job> jobs;
    std::vector<Look*> looks;
    for (const auto& w : all) jobs.push_back(w.job), looks.push_back(w.look.get());
    settle_due();
    carry(jobs.data(), looks.data(), jobs.size());
    for (const auto& w : all)
      if (w.look) w.look->tell(w.job.turned);
    return true;
  } catch (const std::exception& e) {
    if (error) *error = e.what();
    return false;
  }
}

void copy_by(int way, const Storage& from, bool as_srgb, const Target& to, bool turned, std::unique_ptr<Look> look) {
  const auto seen = seen_as(from, as_srgb);
  const auto tell = [&] {
    if (look) look->tell(turned);
  };
  if (way == kPass && to.levels == 1) {
    const Job job{&from, 0, from.shape.layers, seen == VK_FORMAT_R8G8B8A8_SRGB, turned, to};
    std::lock_guard queue(gpu_device_state().queue_lock);
    if (gathering) return gathered.push_back({job, std::move(look)});
    settle_due();
    Look* const one = look.get();
    carry(&job, &one, 1);
    return tell();
  }
  settle_due();
  // what OpenGL makes has SteamVR's format, or the game's if only the bytes go on
  const auto format = seen == to.format ? from.shape.format : to.format;
  if (way <= kVulkan || to.levels > 1 || way_for({1, 1, 1, 1, format}) < 0) {
    transfer(from, as_srgb, to, turned, false, look.get(), from);
    return tell();
  }
  for (std::uint32_t layer = 0; layer < from.shape.layers; ++layer) {
    const Shape shape{to.size.width, to.size.height, 1, 1, format};
    const auto& ready = between(shape);
    settle(ready.copy);
    redraw(way, from.texture, from.target, from.shape, layer, ready, turned);
    auto its = to;
    its.layer += layer;
    transfer(ready, false, its, false, true, layer + 1 == from.shape.layers ? look.get() : nullptr, from);
  }
  tell();
}
}  // namespace venture::gfx::native_gles
