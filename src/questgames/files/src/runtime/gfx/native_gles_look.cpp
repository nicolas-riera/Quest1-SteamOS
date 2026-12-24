// Looking at a game's pictures on their way to SteamVR (native_gles_internal.h, Look).
// SPDX-License-Identifier: GPL-3.0-or-later
//
// 2026-12-24: a game drew 1800 frames at 72 fps, SteamVR took them all, and the panels were black. Three places can lose a picture, and
// from outside they look the same. So a few pictures are read at each of them: the texture, through OpenGL, by the game's own
// context; the same memory, through Vulkan; SteamVR's image, before it goes back.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <vector>

#include "common/environment.h"
#include "common/log.h"
#include "gfx/native_gles_internal.h"
#include "gfx/native_gles_rules.h"

namespace venture::gfx::native_gles {
Buffer::Buffer(VkDeviceSize size) {
  const auto device = gpu_device_state().device;
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = size;
  info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  check(vk.CreateBuffer(device, &info, nullptr, &buffer), "vkCreateBuffer");
  VkMemoryRequirements need{};
  vk.GetBufferMemoryRequirements(device, buffer, &need);
  const VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, need.size,
                                        vk.type(need.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)};
  check(vk.AllocateMemory(device, &allocation, nullptr, &memory), "vkAllocateMemory");
  check(vk.BindBufferMemory(device, buffer, memory, 0), "vkBindBufferMemory");
  void* mapped = nullptr;
  check(vk.MapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory");
  bytes = static_cast<std::uint8_t*>(mapped);
  std::memset(bytes, 0x5a, size);
}
Buffer::~Buffer() {
  if (buffer) vk.DestroyBuffer(gpu_device_state().device, buffer, nullptr);
  if (memory) vk.FreeMemory(gpu_device_state().device, memory, nullptr);
}
void to_host(VkCommandBuffer c) {
  const VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
  vk.CmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
}

namespace {
using Clock = std::chrono::steady_clock;
constexpr int kTimes = 5, kPictures = 3, kSkipped = 30;  // three pictures, five times; none of the first
constexpr auto kApart = std::chrono::seconds(8);

const std::string& folder() {
  static const std::string path = [] {
    const char* p = environment::getenv("VENTURE_XR_DUMP_DIR");
    return std::string(p ? p : "");
  }();
  return path;
}
// What the driver has to say of the game's calls, the first of each.
void GL_APIENTRY said(GLenum, GLenum type, GLuint id, GLenum severity, GLsizei length, const GLchar* text, const void*) {
  static std::mutex mutex;
  static std::vector<GLuint> told;
  std::lock_guard lock(mutex);
  if (severity == GL_DEBUG_SEVERITY_NOTIFICATION || told.size() >= 40 || std::ranges::find(told, id) != told.end()) return;
  told.push_back(id);
  log::warn("gles", "The driver: {} ({:#x}, type {:#x})", std::string_view(text, length < 0 ? std::strlen(text) : std::size_t(length)), id, type);
}
void listen() {
  const auto enable = reinterpret_cast<PFNGLENABLEPROC>(proc("glEnable"));
  auto callback = reinterpret_cast<PFNGLDEBUGMESSAGECALLBACKKHRPROC>(proc("glDebugMessageCallback"));
  if (!callback) callback = reinterpret_cast<PFNGLDEBUGMESSAGECALLBACKKHRPROC>(proc("glDebugMessageCallbackKHR"));
  if (!enable || !callback) return;
  enable(GL_DEBUG_OUTPUT);
  callback(said, nullptr);
  gl_error();
}
std::vector<std::uint8_t> all_eight_bits(const std::uint8_t* bytes, int format, std::size_t count) {
  std::vector<std::uint8_t> out(count * 4);
  const std::size_t size = format == 2 ? 8 : 4;
  for (std::size_t i = 0; i < count; ++i) std::memcpy(&out[i * 4], eight_bits(format, bytes + i * size).data(), 4);
  return out;
}
void write(const std::string& name, const std::vector<std::uint8_t>& rgba, VkExtent2D size, bool bottom_up) {
  const std::uint32_t width = size.width / 2, height = size.height / 2;  // a quarter of it is enough to look at
  std::vector<std::uint8_t> rows;
  rows.reserve(std::size_t(width) * height * 3);
  for (std::uint32_t y = 0; y < height; ++y) {
    const std::uint32_t from = (bottom_up ? height - 1 - y : y) * 2;
    for (std::uint32_t x = 0; x < width; ++x) {
      const auto* p = &rgba[(std::size_t(from) * size.width + x * 2) * 4];
      rows.insert(rows.end(), p, p + 3);
    }
  }
  std::error_code none;
  std::filesystem::create_directories(folder(), none);
  std::ofstream file(std::filesystem::path(folder()) / name, std::ios::binary);
  file << "P6\n" << width << ' ' << height << "\n255\n";
  file.write(reinterpret_cast<const char*>(rows.data()), std::streamsize(rows.size()));
}
// The base level of one layer, by a framebuffer of its own; the game's state is put back.
std::vector<std::uint8_t> read_texture(const Storage& s, int format, std::uint32_t layer) {
  const auto get = gl<PFNGLGETINTEGERVPROC>("glGetIntegerv");
  const auto bind = gl<PFNGLBINDFRAMEBUFFERPROC>("glBindFramebuffer");
  const auto bind_buffer = gl<PFNGLBINDBUFFERPROC>("glBindBuffer");
  const auto store = gl<PFNGLPIXELSTOREIPROC>("glPixelStorei");
  constexpr std::pair<GLenum, GLint> kPacking[] = {{GL_PACK_ALIGNMENT, 4}, {GL_PACK_ROW_LENGTH, 0}, {GL_PACK_SKIP_ROWS, 0}, {GL_PACK_SKIP_PIXELS, 0}};
  GLint before = 0, buffer = 0, packing[4]{};
  get(GL_READ_FRAMEBUFFER_BINDING, &before);
  get(GL_PIXEL_PACK_BUFFER_BINDING, &buffer);
  for (int i = 0; i < 4; ++i) {
    get(kPacking[i].first, &packing[i]);
    store(kPacking[i].first, kPacking[i].second);
  }
  bind_buffer(GL_PIXEL_PACK_BUFFER, 0);
  GLuint framebuffer = 0;
  gl<PFNGLGENFRAMEBUFFERSPROC>("glGenFramebuffers")(1, &framebuffer);
  bind(GL_READ_FRAMEBUFFER, framebuffer);
  if (s.target == GL_TEXTURE_2D_ARRAY)
    gl<PFNGLFRAMEBUFFERTEXTURELAYERPROC>("glFramebufferTextureLayer")(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, s.texture, 0, GLint(layer));
  else
    gl<PFNGLFRAMEBUFFERTEXTURE2DPROC>("glFramebufferTexture2D")(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.texture, 0);
  const std::size_t count = std::size_t(s.shape.width) * s.shape.height;
  const auto read = gl<PFNGLREADPIXELSPROC>("glReadPixels");
  std::vector<std::uint8_t> out(count * 4);
  if (format == 2) {
    std::vector<float> wide(count * 4);
    read(0, 0, GLsizei(s.shape.width), GLsizei(s.shape.height), GL_RGBA, GL_FLOAT, wide.data());
    for (std::size_t i = 0; i < wide.size(); ++i) out[i] = std::uint8_t(std::clamp(wide[i], 0.f, 1.f) * 255 + .5f);
  } else {
    read(0, 0, GLsizei(s.shape.width), GLsizei(s.shape.height), GL_RGBA, format == 3 ? GL_UNSIGNED_INT_2_10_10_10_REV : GL_UNSIGNED_BYTE,
         out.data());
    if (format == 3) out = all_eight_bits(out.data(), format, count);
  }
  const auto e = gl_error();
  bind(GL_READ_FRAMEBUFFER, GLuint(before));
  gl<PFNGLDELETEFRAMEBUFFERSPROC>("glDeleteFramebuffers")(1, &framebuffer);
  bind_buffer(GL_PIXEL_PACK_BUFFER, GLuint(buffer));
  for (int i = 0; i < 4; ++i) store(kPacking[i].first, packing[i]);
  gl_error();
  if (e != GL_NO_ERROR) {
    log::warn("gles", "Look: the game's texture cannot be read, GL error {:#x}", e);
    out.clear();
  }
  return out;
}
std::string words(const Seen& s) {
  if (!s.there) return "not read";
  std::string points;
  for (const auto& p : s.points) points += std::format("{:02x}{:02x}{:02x}{:02x} ", p[0], p[1], p[2], p[3]);
  return std::format("{}mean {:.0f}, {} % not black", points, s.mean, s.lit);
}
}  // namespace

void time_the_gpu() {
  if (folder().empty()) return;
  static const auto text = reinterpret_cast<const char*>(gl<PFNGLGETSTRINGPROC>("glGetString")(GL_EXTENSIONS));
  static const bool there = text && has_extension(text, "GL_EXT_disjoint_timer_query");
  if (!there) return;
  static const auto make = gl<PFNGLGENQUERIESEXTPROC>("glGenQueriesEXT");
  static const auto begin = gl<PFNGLBEGINQUERYEXTPROC>("glBeginQueryEXT");
  static const auto end = gl<PFNGLENDQUERYEXTPROC>("glEndQueryEXT");
  static const auto ready = gl<PFNGLGETQUERYOBJECTUIVEXTPROC>("glGetQueryObjectuivEXT");
  static const auto value = gl<PFNGLGETQUERYOBJECTUI64VEXTPROC>("glGetQueryObjectui64vEXT");
  static const auto context = gl<PFNEGLGETCURRENTCONTEXTPROC>("eglGetCurrentContext");
  // (the queries are of the first context that hands a picture on; the caller holds the queue's lock, or is that context's thread)
  static const EGLContext first = context();
  if (context() != first) return;
  static std::array<GLuint, 8> queries{};
  static std::uint64_t started = 0, read = 0;
  static double busy_ms = 0, most_ms = 0;
  static int pictures = 0;
  static auto since = Clock::now();
  if (!queries[0]) make(GLsizei(queries.size()), queries.data());
  if (started) end(GL_TIME_ELAPSED_EXT);
  for (; read < started; ++read) {
    GLuint done = 0;
    ready(queries[read % queries.size()], GL_QUERY_RESULT_AVAILABLE_EXT, &done);
    if (!done && started - read < queries.size()) break;  // (the oldest is waited for, if it is needed again)
    GLuint64 ns = 0;
    value(queries[read % queries.size()], GL_QUERY_RESULT_EXT, &ns);
    busy_ms += double(ns) / 1e6;
    most_ms = std::max(most_ms, double(ns) / 1e6);
    ++pictures;
  }
  begin(GL_TIME_ELAPSED_EXT, queries[started++ % queries.size()]);
  if (gl_error() != GL_NO_ERROR) started = read = 0;  // the game has a query of its own under way
  const double ms = std::chrono::duration<double, std::milli>(Clock::now() - since).count();
  if (ms < 5000 || !pictures) return;
  log::info("gles", "GPU: {:.0f} % of the time at the game's OpenGL work, {:.1f} ms a picture, {:.1f} at most, {} pictures in {:.1f} s",
            busy_ms * 100 / ms, busy_ms / pictures, most_ms, pictures, ms / 1000);
  busy_ms = most_ms = 0;
  pictures = 0;
  since = Clock::now();
}

std::unique_ptr<Look> Look::due(const Storage& drawn) {
  if (folder().empty() || !drawn.texture) return nullptr;
  static std::mutex mutex;
  static int copies = 0, times = 0, left = 0;
  static Clock::time_point next{};
  std::lock_guard lock(mutex);
  if (!copies++) listen();
  if (copies <= kSkipped) return nullptr;
  if (!left) {
    if (times >= kTimes || Clock::now() < next) return nullptr;
    ++times;
    left = kPictures;
    next = Clock::now() + kApart;
  }
  const int format = format_index(drawn.shape.format);
  if (format < 0) return nullptr;
  auto look = std::unique_ptr<Look>(new Look(drawn));
  look->number_ = times * 10 + kPictures - left--;
  look->format_ = format;
  return look;
}
Look::Look(const Storage& drawn) : drawn_(drawn) {}
void Look::shared(VkCommandBuffer c, VkImage image) {
  const auto& s = drawn_.shape;
  const VkDeviceSize layer = VkDeviceSize(s.width) * s.height * (format_ == 2 ? 8 : 4);
  shared_ = std::make_unique<Buffer>(layer * s.layers);
  VkBufferImageCopy all{};
  all.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, s.layers};
  all.imageExtent = {s.width, s.height, 1};
  vk.CmdCopyImageToBuffer(c, image, VK_IMAGE_LAYOUT_GENERAL, shared_->buffer, 1, &all);
  to_host(c);
}
void Look::steamvr(VkCommandBuffer c, VkImage image, VkExtent2D size, std::uint32_t layer) {
  size_ = size;
  steamvr_ = std::make_unique<Buffer>(VkDeviceSize(size.width) * size.height * (format_ == 2 ? 8 : 4) * drawn_.shape.layers);
  VkBufferImageCopy all{};
  all.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, drawn_.shape.layers};
  all.imageExtent = {size.width, size.height, 1};
  vk.CmdCopyImageToBuffer(c, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, steamvr_->buffer, 1, &all);
  to_host(c);
}
void Look::tell(bool bottom_up) {
  finish();
  const auto& s = drawn_.shape;
  const VkExtent2D own{s.width, s.height};
  const std::size_t count = std::size_t(s.width) * s.height, size = format_ == 2 ? 8 : 4;
  for (std::uint32_t layer = 0; layer < s.layers; ++layer) {
    const auto name = [&](const char* place) { return std::format("look-{}-{}-{}.ppm", number_, layer, place); };
    Seen game, shared, steamvr;
    if (const auto rgba = read_texture(drawn_, format_, layer); !rgba.empty()) {
      game = look_at(rgba.data(), s.width, s.height);
      write(name("1-game"), rgba, own, bottom_up);
    }
    if (shared_) {
      const auto rgba = all_eight_bits(shared_->bytes + count * size * layer, format_, count);
      shared = look_at(rgba.data(), s.width, s.height);
      write(name("2-shared"), rgba, own, bottom_up);
    }
    if (steamvr_) {
      const std::size_t texels = std::size_t(size_.width) * size_.height;
      const auto rgba = all_eight_bits(steamvr_->bytes + texels * size * layer, format_, texels);
      steamvr = look_at(rgba.data(), size_.width, size_.height);
      write(name("3-steamvr"), rgba, size_, false);
    }
    log::info("gles", "Look {}: {}x{}, layer {} of {}, format {}, {}: {}", number_, s.width, s.height, layer + 1, s.layers, int(s.format),
              bottom_up ? "turned over" : "as it is", verdict(game, shared, steamvr));
    log::info("gles", "Look {}: the game's texture {}: {}", number_, drawn_.texture, words(game));
    log::info("gles", "Look {}: the shared memory: {}", number_, words(shared));
    log::info("gles", "Look {}: SteamVR's image: {}", number_, words(steamvr));
  }
}
}  // namespace venture::gfx::native_gles
