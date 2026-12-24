// What a game will ask of the two drivers together, tried on small pictures: at a new engine's first start, and by
// `encore-engine --gles-check`, which prints a line for each. A thing that does not work is not used; the lines say what it was.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <array>
#include <chrono>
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
struct Buffer {
  VkBuffer buffer{};
  VkDeviceMemory memory{};
  std::uint8_t* bytes = nullptr;
  explicit Buffer(VkDeviceSize size) {
    const auto device = gpu_device_state().device;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    check(vk.CreateBuffer(device, &info, nullptr, &buffer), "vkCreateBuffer");
    VkMemoryRequirements need{};
    vk.GetBufferMemoryRequirements(device, buffer, &need);
    const VkMemoryAllocateInfo allocation{
        VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, need.size,
        vk.type(need.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
    check(vk.AllocateMemory(device, &allocation, nullptr, &memory), "vkAllocateMemory");
    check(vk.BindBufferMemory(device, buffer, memory, 0), "vkBindBufferMemory");
    void* mapped = nullptr;
    check(vk.MapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory");
    bytes = static_cast<std::uint8_t*>(mapped);
    std::memset(bytes, 0x5a, size);
  }
  ~Buffer() {
    if (buffer) vk.DestroyBuffer(gpu_device_state().device, buffer, nullptr);
    if (memory) vk.FreeMemory(gpu_device_state().device, memory, nullptr);
  }
};
void to_host(VkCommandBuffer c) {
  const VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
  vk.CmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
}
// Pieces of an image that OpenGL drew in, one after the other, as Vulkan sees them.
void read(VkImage image, std::uint32_t layers, std::vector<VkBufferImageCopy>& pieces, Buffer& to) {
  const auto family = gpu_device_state().queue_family;
  submit([&](VkCommandBuffer c) {
    barrier(c, image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, 1, layers, VK_QUEUE_FAMILY_EXTERNAL, family);
    vk.CmdCopyImageToBuffer(c, image, VK_IMAGE_LAYOUT_GENERAL, to.buffer, std::uint32_t(pieces.size()), pieces.data());
    barrier(c, image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, 1, layers, family, VK_QUEUE_FAMILY_EXTERNAL);
    to_host(c);
  }, true, true, true);
}

// --- the picture: another colour in each quarter of each layer, so that one turned, moved, swapped or read with another tiling shows
constexpr std::uint8_t kColours[2][4][3] = {{{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 0}},
                                            {{0, 255, 255}, {255, 0, 255}, {255, 255, 255}, {0, 0, 0}}};
void compare(const Storage& storage) {
  const auto layers = storage.shape.layers;
  const int w = int(storage.shape.width) / 2, h = int(storage.shape.height) / 2;
  std::vector<VkBufferImageCopy> places;
  for (std::uint32_t layer = 0; layer < layers; ++layer)
    for (int q = 0; q < 4; ++q)
      for (int corner = 0; corner < 2; ++corner) {
        VkBufferImageCopy r{};
        r.bufferOffset = places.size() * 4;
        r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
        r.imageOffset = {q % 2 * w + (corner ? w - 2 : 1), q / 2 * h + (corner ? h - 2 : 1), 0};
        r.imageExtent = {1, 1, 1};
        places.push_back(r);
      }
  for (auto image : {storage.image, storage.srgb}) {  // each of the images that share the bytes
    if (!image) continue;
    Buffer seen(places.size() * 4);
    read(image, layers, places, seen);
    int wrong = 0;
    std::string first;
    for (std::size_t i = 0; i < places.size(); ++i) {
      const auto *texel = seen.bytes + i * 4, *c = kColours[i / 8][i / 2 % 4];
      if (!std::memcmp(texel, c, 3)) continue;
      if (!wrong++)
        first = std::format("layer {} quarter {}: {:02x}{:02x}{:02x} for {:02x}{:02x}{:02x}{}", i / 8, i / 2 % 4, texel[0], texel[1],
                            texel[2], c[0], c[1], c[2], image == storage.srgb ? " (read as sRGB)" : "");
    }
    if (wrong) stop(std::format("Vulkan sees {} of {} places in other colours; {}", wrong, places.size(), first));
  }
}

struct Texture {  // one of the check's own, with its framebuffer, both bound
  GLuint name = 0, framebuffer = 0;
  GLenum target;
  std::shared_ptr<Storage> storage;
  Texture(std::uint32_t layers, VkFormat format, bool shared = true) : target(layers > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D) {
    gl_error();
    gl<PFNGLGENTEXTURESPROC>("glGenTextures")(1, &name);
    gl<PFNGLBINDTEXTUREPROC>("glBindTexture")(target, name);
    gl<PFNGLGENFRAMEBUFFERSPROC>("glGenFramebuffers")(1, &framebuffer);
    gl<PFNGLBINDFRAMEBUFFERPROC>("glBindFramebuffer")(GL_FRAMEBUFFER, framebuffer);
    gl<PFNGLVIEWPORTPROC>("glViewport")(0, 0, kWidth, kHeight);
    if (!shared) {
      gl<PFNGLTEXSTORAGE3DPROC>("glTexStorage3D")(target, 1, GL_RGBA8, kWidth, kHeight, GLsizei(layers));
      return;
    }
    std::string why;
    storage = allocate(name, target, {kWidth, kHeight, layers, 1, format}, &why);
    if (!storage) stop(why);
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
  const int w = kWidth / 2, h = kHeight / 2;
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
void exchange(VkFormat format, std::uint32_t layers) {
  Texture t(layers, format);
  clear_quarters(t, layers);
  compare(*t.storage);
}
// Vulkan clears a texture thirty times, the last time in another colour, and OpenGL reads it at once.
void other_way() {
  Texture t(2, VK_FORMAT_R8G8B8A8_UNORM);
  t.attach(1);
  submit([&](VkCommandBuffer c) {
    const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 2};
    for (int i = 0; i < 30; ++i) {
      const VkClearColorValue colour{{i == 29 ? 0.f : 1.f, i == 29 ? 1.f : 0.f, 0, 1}};
      vk.CmdClearColorImage(c, t.storage->image, VK_IMAGE_LAYOUT_GENERAL, &colour, 1, &all);
      barrier(c, t.storage->image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, 1, 2);
    }
  });
  std::uint8_t texel[4]{};
  gl<PFNGLREADPIXELSPROC>("glReadPixels")(kWidth / 2, kHeight / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, texel);
  check_gl("glReadPixels");
  if (texel[0] != 0 || texel[1] != 255)
    stop(std::format("OpenGL read {:02x}{:02x}{:02x} where Vulkan's last colour is 00ff00", texel[0], texel[1], texel[2]));
}

// --- drawing, as games do
GLuint program(const char* vertex, const char* fragment) {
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
void draw(const char* vertex, const char* fragment) {
  const GLuint p = program(vertex, fragment);
  gl<PFNGLUSEPROGRAMPROC>("glUseProgram")(p);
  gl<PFNGLDRAWARRAYSPROC>("glDrawArrays")(GL_TRIANGLES, 0, 3);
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
std::string foveated(bool shared) {
  Texture t(2, VK_FORMAT_R8G8B8A8_UNORM, shared);
  const Fov eye{-.785f, .785f, .785f, -.785f};
  if (const auto e = foveate_now(t.name, 2, -1, 3, {eye, eye}); e != GL_NO_ERROR) stop(std::format("GL error {:#x} setting it", e));
  gl<PFNGLFRAMEBUFFERTEXTUREMULTIVIEWOVRPROC>("glFramebufferTextureMultiviewOVR")(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, t.name,
                                                                                0, 0, 2);
  t.complete();
  draw(kMultiviewVertex, kStripes);
  std::vector<std::uint8_t> row(kWidth * 4);
  if (shared) {
    std::vector<VkBufferImageCopy> pieces(1);
    pieces[0].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 1};
    pieces[0].imageOffset = {0, kHeight / 2, 0};
    pieces[0].imageExtent = {kWidth, 1, 1};
    Buffer seen(row.size());
    read(t.storage->image, 2, pieces, seen);
    std::memcpy(row.data(), seen.bytes, row.size());
  } else {
    gl<PFNGLBINDFRAMEBUFFERPROC>("glBindFramebuffer")(GL_FRAMEBUFFER, 0);
    gl<PFNGLBINDFRAMEBUFFERPROC>("glBindFramebuffer")(GL_FRAMEBUFFER, t.framebuffer);
    t.attach(1);
    gl<PFNGLREADPIXELSPROC>("glReadPixels")(0, kHeight / 2, kWidth, 1, GL_RGBA, GL_UNSIGNED_BYTE, row.data());
    check_gl("glReadPixels");
  }
  const int middle = stripes_left(row.data() + (kWidth / 2 - 64) * 4, 128), edge = stripes_left(row.data() + 4 * 4, 64);
  const auto text = std::format("{} % of the stripes in the middle, {} % at the edge", middle, edge);
  if (middle <= 95 || edge >= 60) stop("it is not foveated: " + text);
  return text;
}

// --- a frame's cost: both layers cleared, the copy to SteamVR's image, all of it done
double frame_ms(VkImage to) {
  Texture t(2, VK_FORMAT_R8G8B8A8_SRGB);
  constexpr int kFrames = 40;
  const auto begin = Clock::now();
  for (int i = 0; i < kFrames; ++i) {
    clear_quarters(t, 2);
    std::string why;
    if (!copy(*t.storage, false, to, {kWidth, kHeight}, 1, true, &why)) stop(why);
  }
  finish();
  return ms_since(begin) / kFrames;
}
struct Target {  // as SteamVR's
  VkImage image{};
  VkDeviceMemory memory{};
  Target(VkFormat format, std::uint32_t size_x, std::uint32_t size_y, VkSampleCountFlagBits samples, VkImageUsageFlags usage) {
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
  Target(const Target&) = delete;
  ~Target() {
    if (image) vk.DestroyImage(gpu_device_state().device, image, nullptr);
    if (memory) vk.FreeMemory(gpu_device_state().device, memory, nullptr);
  }
};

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
  Target many(format, size, size, samples, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (resolves ? 0 : VK_IMAGE_USAGE_TRANSFER_SRC_BIT));
  std::unique_ptr<Target> single;
  if (resolves)
    single = std::make_unique<Target>(format, size, size, VK_SAMPLE_COUNT_1_BIT,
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
  }, false, false, true);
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

// --- Android's own way, should the memory above not be understood: a gralloc buffer, as an EGLImage and as a Vulkan image. A line of the
// report, not used yet.
struct BufferDescription {  // AHardwareBuffer_Desc
  std::uint32_t width, height, layers, format;
  std::uint64_t usage;
  std::uint32_t stride = 0, reserved0 = 0;
  std::uint64_t reserved1 = 0;
};
std::string android_buffer(std::uint32_t layers) {
  const auto allocate_buffer = reinterpret_cast<int (*)(const BufferDescription*, void**)>(bionic("libnativewindow.so", "AHardwareBuffer_allocate"));
  const auto release = reinterpret_cast<void (*)(void*)>(bionic("libnativewindow.so", "AHardwareBuffer_release"));
  if (!allocate_buffer || !release) return "no AHardwareBuffer here";
  void* buffer = nullptr;
  constexpr std::uint64_t kSampled = 1ull << 8, kDrawn = 1ull << 9;
  const BufferDescription wanted{kWidth, kHeight, layers, 1 /* RGBA8 */, kSampled | kDrawn};
  if (const int e = allocate_buffer(&wanted, &buffer); e || !buffer) return std::format("AHardwareBuffer_allocate: {}", e);
  std::unique_ptr<void, void (*)(void*)> owner(buffer, release);
  // What EGL takes is the ANativeWindowBuffer inside: it begins with this mark
  void* native = nullptr;
  for (std::size_t at = 0; at < 64 && !native; at += 8) {
    std::uint32_t mark;
    std::memcpy(&mark, static_cast<char*>(buffer) + at, 4);
    if (mark == 0x5f626672) native = static_cast<char*>(buffer) + at;  // "_bfr"
  }
  if (!native) return "no ANativeWindowBuffer in it";
  const EGLint kept[]{EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
  const auto image = gl<PFNEGLCREATEIMAGEKHRPROC>("eglCreateImageKHR")(display(), EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID,
                                                                      static_cast<EGLClientBuffer>(native), kept);
  if (image == EGL_NO_IMAGE_KHR) return std::format("eglCreateImageKHR: {:#x}", gl<PFNEGLGETERRORPROC>("eglGetError")());
  gl_error();
  GLuint name = 0;
  gl<PFNGLGENTEXTURESPROC>("glGenTextures")(1, &name);
  const GLenum target = layers > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
  gl<PFNGLBINDTEXTUREPROC>("glBindTexture")(target, name);
  gl<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>("glEGLImageTargetTexture2DOES")(target, image);
  const auto e = gl_error();
  gl<PFNGLDELETETEXTURESPROC>("glDeleteTextures")(1, &name);
  gl<PFNEGLDESTROYIMAGEKHRPROC>("eglDestroyImageKHR")(display(), image);
  return e ? std::format("glEGLImageTargetTexture2DOES: {:#x}", e) : "a texture of it is made";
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

void check_shortly() { exchange(VK_FORMAT_R8G8B8A8_SRGB, 2); }

void check_everything(Found& found) {
  const auto none = [](auto&& f) { return [f] { return f(), std::string(); }; };
  found = {};
  // the memory, in the way that cannot be wrong about the order
  ways = {false, false};
  bool all = true;
  for (auto [format, name] : {std::pair{VK_FORMAT_R8G8B8A8_SRGB, "sRGB"}, std::pair{VK_FORMAT_R8G8B8A8_UNORM, "RGBA8"},
                              std::pair{VK_FORMAT_R16G16B16A16_SFLOAT, "RGBA16F"}, std::pair{VK_FORMAT_A2B10G10R10_UNORM_PACK32, "RGB10_A2"}})
    for (std::uint32_t layers : {1u, 2u}) {
      const bool eight = format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_R8G8B8A8_UNORM;
      const bool ok = line(std::format("memory shared, {}, {} layer{}, glFinish and a CPU wait", name, layers, layers > 1 ? "s" : ""),
                           [&, format = format] {
                             if (eight) return exchange(format, layers), std::string();
                             Texture t(layers, format);  // (made and attached; other texels than four bytes are not read back)
                             t.attach(layers - 1);
                             return std::string();
                           });
      if (eight) all &= ok;
    }
  if (!all) {
    for (std::uint32_t layers : {1u, 2u})
      line(std::format("(a gralloc buffer instead, {} layers)", layers), [&] { return android_buffer(layers); });
    stop("Vulkan and OpenGL do not see the same picture in one memory");
  }
  line("Vulkan's work before OpenGL's, a CPU wait", none(other_way));
  // the order, on the GPU
  ways = {true, false};
  found.drawn_fd = line("OpenGL's work before Vulkan's, a sync file", none([] {
    exchange(VK_FORMAT_R8G8B8A8_SRGB, 2);
    if (!ways.drawn_fd) stop("no descriptor");
  }));
  ways = {found.drawn_fd, true};
  found.done_fd = line("Vulkan's work before OpenGL's, a sync file", [] {
    waited = {};
    for (int i = 0; i < 5; ++i) other_way();
    if (!ways.done_fd) stop("vkGetSemaphoreFdKHR gives none within 100 ms of vkQueueSubmit");
    return std::format("{} had to be asked for again, {:.2f} ms at worst", waited.again, waited.worst_ms);
  });
  // what a frame costs, each way
  line("a frame, both eyes cleared and copied to SteamVR's image", [&] {
    Target to(VK_FORMAT_R8G8B8A8_SRGB, kWidth, kHeight, VK_SAMPLE_COUNT_1_BIT,
              VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    std::string text;
    for (Ways w : {Ways{true, true}, Ways{true, false}, Ways{false, false}}) {
      if ((w.drawn_fd && !found.drawn_fd) || (w.done_fd && !found.done_fd)) continue;
      ways = w;
      const double ms = frame_ms(to.image);
      text += std::format("{}{:.2f} ms {}", text.empty() ? "" : ", ", ms,
                          w.done_fd ? "with sync files both ways" : w.drawn_fd ? "with one and a CPU wait" : "with glFinish and a CPU wait");
    }
    return text;
  });
  ways = {found.drawn_fd, found.done_fd};
  // what a game draws with
  found.layered = line("multiview, two layers", none([] { multiview(0); }));
  found.layered &= line("multiview, two layers, 4 samples rendered to the texture", none([] { multiview(4); }));
  found.single = line("4 samples rendered to a texture of one layer", none(multisampled));
  line("foveation, high, on OpenGL's own texture", [] { return foveated(false); });
  found.foveated = line("foveation, high, on the shared one", [] { return foveated(true); });
  // Vulkan games
  for (auto samples : {VK_SAMPLE_COUNT_1_BIT, VK_SAMPLE_COUNT_4_BIT})
    for (bool drawn : {true, false})
      line(std::format("Vulkan, two views in a pass, {} sample{}, {}", int(samples), samples > 1 ? "s, resolved" : "", drawn ? "drawn" : "cleared alone"),
           [&] { return vulkan_eyes(drawn, samples); });
  gl_error();
}
}  // namespace venture::gfx::native_gles
