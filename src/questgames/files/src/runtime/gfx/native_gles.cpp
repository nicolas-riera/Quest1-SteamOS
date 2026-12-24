// SPDX-License-Identifier: GPL-3.0-or-later
#include "gfx/native_gles.h"

#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <vector>

#include "common/environment.h"
#include "common/log.h"
#include "common/paths.h"
#include "gfx/gpu_device_internal.h"
#include "gfx/native_gles_rules.h"

namespace venture::gfx::native_gles {
namespace {
void* egl_library = nullptr;
void* gles_library = nullptr;
void* (*bionic_symbol)(void*, const char*) = nullptr;
PFNEGLGETPROCADDRESSPROC get_proc = nullptr;
EGLDisplay egl = EGL_NO_DISPLAY;
bool on = false, remembers = false, foveates = false;
std::string steps;

[[noreturn]] void stop(const std::string& why) { throw std::runtime_error(why); }
void step(const std::string& text) {
  steps += "  " + text + "\n";
  log::info("gles", "Own driver: {}", text);
}
template <class T>
T gl(const char* name) {
  auto f = reinterpret_cast<T>(proc(name));
  if (!f) stop(std::string(name) + " is missing");
  return f;
}
GLenum gl_error() {
  static const auto get = gl<PFNGLGETERRORPROC>("glGetError");
  GLenum first = GL_NO_ERROR;
  for (int i = 0; i < 16; ++i) {
    const GLenum e = get();
    if (e == GL_NO_ERROR) break;
    if (first == GL_NO_ERROR) first = e;
  }
  return first;
}
void check_gl(const char* what) {
  if (const auto e = gl_error(); e != GL_NO_ERROR) stop(std::format("{}: GL error {:#x}", what, e));
}
void check(VkResult r, const char* what) {
  if (r != VK_SUCCESS) stop(std::format("{}: VkResult {}", what, int(r)));
}
GLenum gl_format(VkFormat f) {
  switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM: return GL_RGBA8;
    case VK_FORMAT_R8G8B8A8_SRGB: return GL_SRGB8_ALPHA8;
    case VK_FORMAT_R16G16B16A16_SFLOAT: return GL_RGBA16F;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return GL_RGB10_A2;
    default: return 0;
  }
}

// The Vulkan side, on the device that OpenXR and the engine share.
#define DEVICE_CALLS(X)                                                                                                   \
  X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements2) X(AllocateMemory) X(FreeMemory) X(BindImageMemory)          \
  X(GetMemoryFdKHR) X(CreateCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer)                \
  X(ResetCommandBuffer) X(CmdPipelineBarrier) X(CmdBlitImage) X(CmdCopyImageToBuffer) X(CreateFence) X(WaitForFences)       \
  X(ResetFences) X(CreateSemaphore) X(ImportSemaphoreFdKHR) X(GetSemaphoreFdKHR) X(QueueSubmit) X(CreateBuffer)             \
  X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) X(MapMemory)
struct Calls {
#define X(name) PFN_vk##name name = nullptr;
  DEVICE_CALLS(X)
#undef X
  VkPhysicalDeviceMemoryProperties memory{};
  bool load() {
    auto& gpu = gpu_device_state();
    const auto instance = [&](const char* name) { return gpu.get_instance_proc_addr(gpu.instance, name); };
    const auto get = reinterpret_cast<PFN_vkGetDeviceProcAddr>(instance("vkGetDeviceProcAddr"));
    if (!get) return false;
#define X(name)                                                                  \
  name = reinterpret_cast<PFN_vk##name>(get(gpu.device, "vk" #name)); \
  if (!name) stop("vk" #name " is missing");
    DEVICE_CALLS(X)
#undef X
    reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(instance("vkGetPhysicalDeviceMemoryProperties"))(
        gpu.physical_device, &memory);
    return true;
  }
  std::uint32_t type(std::uint32_t bits, VkMemoryPropertyFlags wanted) const {
    for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i)
      if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
    stop("no memory type fits");
  }
} vk;

// The copies on their way, one command buffer each. Eight: two eyes of four pictures.
struct Slot {
  VkCommandBuffer command{};
  VkFence fence{};
  VkSemaphore drawn{}, done{};  // OpenGL's work before it, and what OpenGL waits for after it
  bool pending = false;
};
std::mutex slots_lock;
std::array<Slot, 8> slots;
std::size_t next_slot = 0;
VkCommandPool pool{};

void make_slots() {
  VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  info.queueFamilyIndex = gpu_device_state().queue_family;
  const auto device = gpu_device_state().device;
  check(vk.CreateCommandPool(device, &info, nullptr, &pool), "vkCreateCommandPool");
  for (auto& s : slots) {
    VkCommandBufferAllocateInfo commands{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool,
                                         VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    check(vk.AllocateCommandBuffers(device, &commands, &s.command), "vkAllocateCommandBuffers");
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    check(vk.CreateFence(device, &fence, nullptr, &s.fence), "vkCreateFence");
    VkSemaphoreCreateInfo plain{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    check(vk.CreateSemaphore(device, &plain, nullptr, &s.drawn), "vkCreateSemaphore");
    VkExportSemaphoreCreateInfo out{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO, nullptr,
                                    VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
    plain.pNext = &out;
    check(vk.CreateSemaphore(device, &plain, nullptr, &s.done), "vkCreateSemaphore (sync fd)");
  }
}
void wait(Slot& s) {
  if (!s.pending) return;
  for (int seconds = 0;; ++seconds) {
    const auto r = vk.WaitForFences(gpu_device_state().device, 1, &s.fence, VK_TRUE, 1'000'000'000);
    if (r == VK_SUCCESS) break;
    if (r != VK_TIMEOUT || seconds >= 10) check(r, "vkWaitForFences");
  }
  check(vk.ResetFences(gpu_device_state().device, 1, &s.fence), "vkResetFences");
  s.pending = false;
}
// What the current context drew so far, as a descriptor. -1: it is done already.
int drawn_so_far() {
  static const auto create = gl<PFNEGLCREATESYNCKHRPROC>("eglCreateSyncKHR");
  static const auto destroy = gl<PFNEGLDESTROYSYNCKHRPROC>("eglDestroySyncKHR");
  static const auto dup = gl<PFNEGLDUPNATIVEFENCEFDANDROIDPROC>("eglDupNativeFenceFDANDROID");
  static const auto flush = gl<PFNGLFLUSHPROC>("glFlush");
  const auto sync = create(egl, EGL_SYNC_NATIVE_FENCE_ANDROID, nullptr);
  if (sync == EGL_NO_SYNC_KHR) stop("no fence for what the game drew");
  flush();  // the descriptor exists from the flush on
  const int fd = dup(egl, sync);
  destroy(egl, sync);
  return fd;
}
// The current context's next work waits for it, on the GPU. Takes the descriptor.
void wait_in_gl(int fd) {
  if (fd < 0) return;
  static const auto create = gl<PFNEGLCREATESYNCKHRPROC>("eglCreateSyncKHR");
  static const auto destroy = gl<PFNEGLDESTROYSYNCKHRPROC>("eglDestroySyncKHR");
  static const auto wait_sync = gl<PFNEGLWAITSYNCKHRPROC>("eglWaitSyncKHR");
  const EGLint attributes[]{EGL_SYNC_NATIVE_FENCE_FD_ANDROID, fd, EGL_NONE};
  const auto sync = create(egl, EGL_SYNC_NATIVE_FENCE_ANDROID, attributes);
  if (sync == EGL_NO_SYNC_KHR) {
    ::close(fd);
    stop("OpenGL does not take Vulkan's fence");
  }
  const auto waits = wait_sync(egl, sync, 0);
  destroy(egl, sync);
  if (waits != EGL_TRUE) stop("OpenGL does not wait for Vulkan's fence");
}
void barrier(VkCommandBuffer c, VkImage image, VkImageLayout from, VkImageLayout to, std::uint32_t levels,
             std::uint32_t layers, std::uint32_t from_family = VK_QUEUE_FAMILY_IGNORED,
             std::uint32_t to_family = VK_QUEUE_FAMILY_IGNORED) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = from == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = from_family;
  b.dstQueueFamilyIndex = to_family;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, layers};
  vk.CmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                        nullptr, 1, &b);
}
// `record` between OpenGL's work before and its work after. Returns the slot, whose fence says when it is done.
// after_drawing: false for work that has nothing of OpenGL's to wait for (no context is needed then).
template <class F>
Slot& submit(F&& record, bool after_drawing = true, bool gl_waits = true) {
  auto& gpu = gpu_device_state();
  std::lock_guard queue(gpu.queue_lock);  // always before slots_lock: VrApi's callers hold it already
  std::lock_guard one(slots_lock);
  auto& s = slots[next_slot++ % slots.size()];
  wait(s);
  bool waits = false;
  if (after_drawing) {
    // -1 says "done already" to Vulkan too
    const int fd = drawn_so_far();
    VkImportSemaphoreFdInfoKHR in{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR, nullptr, s.drawn,
                                  VK_SEMAPHORE_IMPORT_TEMPORARY_BIT, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT, fd};
    if (fd >= 0) {
      if (const auto r = vk.ImportSemaphoreFdKHR(gpu.device, &in); r != VK_SUCCESS) {
        ::close(fd);
        check(r, "vkImportSemaphoreFdKHR");
      }
      waits = true;
    }
  }
  check(vk.ResetCommandBuffer(s.command, 0), "vkResetCommandBuffer");
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  check(vk.BeginCommandBuffer(s.command, &begin), "vkBeginCommandBuffer");
  record(s.command);
  check(vk.EndCommandBuffer(s.command), "vkEndCommandBuffer");
  const VkPipelineStageFlags everything = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  info.waitSemaphoreCount = waits;
  info.pWaitSemaphores = &s.drawn;
  info.pWaitDstStageMask = &everything;
  info.commandBufferCount = 1;
  info.pCommandBuffers = &s.command;
  info.signalSemaphoreCount = gl_waits;
  info.pSignalSemaphores = &s.done;
  check(vk.QueueSubmit(gpu.queue, 1, &info, s.fence), "vkQueueSubmit");
  s.pending = true;
  if (gl_waits) {
    int fd = -1;
    const VkSemaphoreGetFdInfoKHR out{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, nullptr, s.done,
                                      VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
    check(vk.GetSemaphoreFdKHR(gpu.device, &out, &fd), "vkGetSemaphoreFdKHR");
    wait_in_gl(fd);
  }
  return s;
}

VkImage make_image(const Shape& shape, VkFormat format, VkImageCreateFlags flags) {
  VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr,
                                           VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external};
  info.flags = flags;
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {shape.width, shape.height, 1};
  info.mipLevels = shape.levels;
  info.arrayLayers = shape.layers;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  VkImage image{};
  check(vk.CreateImage(gpu_device_state().device, &info, nullptr, &image), "vkCreateImage");
  return image;
}
VkMemoryRequirements requirements(VkImage image, bool* dedicated = nullptr) {
  VkImageMemoryRequirementsInfo2 of{VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, nullptr, image};
  VkMemoryDedicatedRequirements own{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
  VkMemoryRequirements2 out{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, &own};
  vk.GetImageMemoryRequirements2(gpu_device_state().device, &of, &out);
  if (dedicated) *dedicated = own.requiresDedicatedAllocation;
  return out.memoryRequirements;
}

// --- the check at the start
struct Colour {
  std::uint8_t rgb[3];
};
// One for each quarter of each layer: a picture turned, moved, swapped or read with another tiling shows.
constexpr Colour kColours[2][4] = {{{{255, 0, 0}}, {{0, 255, 0}}, {{0, 0, 255}}, {{255, 255, 0}}},
                                   {{{0, 255, 255}}, {{255, 0, 255}}, {{255, 255, 255}}, {{0, 0, 0}}}};
void check_exchange(VkFormat format, std::uint32_t layers) {
  const Shape shape{1216, 1344, layers, 1, format};  // an eye of the Quest 1
  const GLenum target = layers > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
  GLuint texture = 0, framebuffer = 0;
  gl<PFNGLGENTEXTURESPROC>("glGenTextures")(1, &texture);
  gl<PFNGLBINDTEXTUREPROC>("glBindTexture")(target, texture);
  std::string why;
  auto storage = allocate(texture, target, shape, &why);
  if (!storage) stop(why);
  gl<PFNGLGENFRAMEBUFFERSPROC>("glGenFramebuffers")(1, &framebuffer);
  gl<PFNGLBINDFRAMEBUFFERPROC>("glBindFramebuffer")(GL_FRAMEBUFFER, framebuffer);
  gl<PFNGLENABLEPROC>("glEnable")(GL_SCISSOR_TEST);
  const int w = int(shape.width) / 2, h = int(shape.height) / 2;
  for (std::uint32_t layer = 0; layer < layers; ++layer) {
    if (layers > 1)
      gl<PFNGLFRAMEBUFFERTEXTURELAYERPROC>("glFramebufferTextureLayer")(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0,
                                                                        GLint(layer));
    else
      gl<PFNGLFRAMEBUFFERTEXTURE2DPROC>("glFramebufferTexture2D")(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, texture, 0);
    if (gl<PFNGLCHECKFRAMEBUFFERSTATUSPROC>("glCheckFramebufferStatus")(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
      stop("OpenGL cannot draw into Vulkan's memory");
    for (int q = 0; q < 4; ++q) {
      const auto& c = kColours[layer][q].rgb;
      gl<PFNGLSCISSORPROC>("glScissor")(q % 2 * w, q / 2 * h, w, h);
      gl<PFNGLCLEARCOLORPROC>("glClearColor")(c[0] / 255.f, c[1] / 255.f, c[2] / 255.f, 1);
      gl<PFNGLCLEARPROC>("glClear")(GL_COLOR_BUFFER_BIT);
    }
  }
  check_gl("drawing into Vulkan's memory");

  // near both corners of each quarter, through each of the images that share the bytes
  const auto device = gpu_device_state().device;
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
  VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  buffer_info.size = places.size() * 4;
  buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  VkBuffer buffer{};
  check(vk.CreateBuffer(device, &buffer_info, nullptr, &buffer), "vkCreateBuffer");
  VkMemoryRequirements need{};
  vk.GetBufferMemoryRequirements(device, buffer, &need);
  VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  allocation.allocationSize = need.size;
  allocation.memoryTypeIndex =
      vk.type(need.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  VkDeviceMemory memory{};
  check(vk.AllocateMemory(device, &allocation, nullptr, &memory), "vkAllocateMemory");
  check(vk.BindBufferMemory(device, buffer, memory, 0), "vkBindBufferMemory");
  void* mapped = nullptr;
  check(vk.MapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory");
  std::string wrong;
  for (auto image : {storage->image, storage->srgb}) {
    if (!image) continue;
    std::memset(mapped, 0x5a, places.size() * 4);
    const auto family = gpu_device_state().queue_family;
    auto& s = submit([&](VkCommandBuffer c) {
      barrier(c, image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, 1, layers, VK_QUEUE_FAMILY_EXTERNAL, family);
      vk.CmdCopyImageToBuffer(c, image, VK_IMAGE_LAYOUT_GENERAL, buffer, std::uint32_t(places.size()), places.data());
      barrier(c, image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, 1, layers, family, VK_QUEUE_FAMILY_EXTERNAL);
      VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
      vk.CmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
    });
    wait(s);  // (nobody else has any of this yet)
    const auto* texel = static_cast<const std::uint8_t*>(mapped);
    for (std::size_t i = 0; i < places.size(); ++i, texel += 4) {
      const auto& c = kColours[i / 8][i / 2 % 4].rgb;
      if (std::memcmp(texel, c, 3) != 0 && wrong.empty())
        wrong = std::format("format {} layer {} quarter {}: {:02x}{:02x}{:02x} for {:02x}{:02x}{:02x}{}", int(format), i / 8,
                            i / 2 % 4, texel[0], texel[1], texel[2], c[0], c[1], c[2], image == storage->srgb ? " (as sRGB)" : "");
    }
  }
  vk.DestroyBuffer(device, buffer, nullptr);
  vk.FreeMemory(device, memory, nullptr);
  gl<PFNGLDISABLEPROC>("glDisable")(GL_SCISSOR_TEST);
  gl<PFNGLBINDFRAMEBUFFERPROC>("glBindFramebuffer")(GL_FRAMEBUFFER, 0);
  gl<PFNGLDELETEFRAMEBUFFERSPROC>("glDeleteFramebuffers")(1, &framebuffer);
  gl<PFNGLDELETETEXTURESPROC>("glDeleteTextures")(1, &texture);
  check_gl("after the exchange");
  if (!wrong.empty()) stop("Vulkan sees other colours than OpenGL drew: " + wrong);
}

// --- the memory of failed starts
std::filesystem::path tries_file() { return paths::data_dir() / "own-gles.tries"; }
std::string engine_id() {
  std::error_code none;
  const std::filesystem::path self("/proc/self/exe");
  const auto size = std::filesystem::file_size(self, none);
  const auto time = std::filesystem::last_write_time(self, none).time_since_epoch().count();
  return std::format("{:x}-{:x}", size, time);
}
int before = 0;      // starts that failed until now
bool noted = false;  // this one counts as one more, for the time being
int shown = 0;
void write_note(int count) {
  if (count) return paths::atomic_write(tries_file(), write_tries({count}, engine_id()));
  std::error_code none;
  std::filesystem::remove(tries_file(), none);
}
// While something is done with the driver that might end the game; settled(true): pictures were shown, all is forgotten.
void note() {
  if (std::exchange(noted, true)) return;
  write_note(before + 1);
}
void settled(bool shows) {
  if (!std::exchange(noted, false)) return;
  if (shows) before = 0;
  write_note(before);
}
void picture_shown() {
  if (noted && ++shown >= 30) settled(true);
}
bool may_try() {
  std::ifstream in(tries_file());
  const std::string text((std::istreambuf_iterator<char>(in)), {});
  before = read_tries(text, engine_id()).count;
  return before < kTries;
}

void load_driver() {
  void* hybris = dlopen("libhybris-common.so.1", RTLD_NOW | RTLD_LOCAL);
  if (!hybris) stop("no libhybris");
  const auto open = reinterpret_cast<void* (*)(const char*, int)>(dlsym(hybris, "android_dlopen"));
  bionic_symbol = reinterpret_cast<void* (*)(void*, const char*)>(dlsym(hybris, "android_dlsym"));
  const auto error = reinterpret_cast<char* (*)()>(dlsym(hybris, "android_dlerror"));
  if (!open || !bionic_symbol) stop("libhybris has no android_dlopen");
  // The vendor's own libraries, not Android's libEGL.so in front of them: that one wants its loader and its thread slots.
  for (auto [library, name] : {std::pair{&egl_library, "libEGL_adreno.so"}, std::pair{&gles_library, "libGLESv2_adreno.so"}})
    if (*library = open(name, RTLD_NOW); !*library) {
      const char* why = error ? error() : nullptr;
      stop(std::format("{}: {}", name, why ? why : "not loaded"));
    }
  get_proc = reinterpret_cast<PFNEGLGETPROCADDRESSPROC>(bionic_symbol(egl_library, "eglGetProcAddress"));
  if (!get_proc) stop("no eglGetProcAddress");
}
void open_display() {
  egl = gl<PFNEGLGETDISPLAYPROC>("eglGetDisplay")(EGL_DEFAULT_DISPLAY);
  EGLint major = 0, minor = 0;
  if (egl == EGL_NO_DISPLAY || !gl<PFNEGLINITIALIZEPROC>("eglInitialize")(egl, &major, &minor))
    stop(std::format("eglInitialize: {:#x}", gl<PFNEGLGETERRORPROC>("eglGetError")()));
  const char* extensions = gl<PFNEGLQUERYSTRINGPROC>("eglQueryString")(egl, EGL_EXTENSIONS);
  step(std::format("EGL {}.{}", major, minor));
  for (auto name : {"EGL_ANDROID_native_fence_sync", "EGL_KHR_fence_sync", "EGL_KHR_wait_sync"})
    if (!extensions || !has_extension(extensions, name)) stop(std::string(name) + " is missing");
}
void try_all() {
  load_driver();
  step("libEGL_adreno.so and libGLESv2_adreno.so loaded");
  std::string why;
  if (!create_device_for_native_gles(&why)) stop("Vulkan device: " + why);
  if (!vk.load()) stop("Vulkan's calls");
  make_slots();
  open_display();

  const EGLint config_wanted[]{EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8,
                               EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
  EGLConfig config{};
  EGLint count = 0;
  if (!gl<PFNEGLCHOOSECONFIGPROC>("eglChooseConfig")(egl, config_wanted, &config, 1, &count) || !count) stop("no EGL config");
  gl<PFNEGLBINDAPIPROC>("eglBindAPI")(EGL_OPENGL_ES_API);
  const EGLint version[]{EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}, one[]{EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
  const auto context = gl<PFNEGLCREATECONTEXTPROC>("eglCreateContext")(egl, config, EGL_NO_CONTEXT, version);
  const auto surface = gl<PFNEGLCREATEPBUFFERSURFACEPROC>("eglCreatePbufferSurface")(egl, config, one);
  const auto make_current = gl<PFNEGLMAKECURRENTPROC>("eglMakeCurrent");
  struct Leave {
    PFNEGLMAKECURRENTPROC make_current;
    EGLContext context;
    EGLSurface surface;
    ~Leave() {
      make_current(egl, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      if (context) reinterpret_cast<PFNEGLDESTROYCONTEXTPROC>(proc("eglDestroyContext"))(egl, context);
      if (surface) reinterpret_cast<PFNEGLDESTROYSURFACEPROC>(proc("eglDestroySurface"))(egl, surface);
    }
  } leave{make_current, context, surface};
  if (!context || !surface || !make_current(egl, surface, surface, context)) stop("no OpenGL ES context");
  const auto text = [](GLenum name) {
    const auto* s = gl<PFNGLGETSTRINGPROC>("glGetString")(name);
    return std::string(s ? reinterpret_cast<const char*>(s) : "");
  };
  step(std::format("{}, {}", text(GL_RENDERER), text(GL_VERSION)));
  const auto extensions = text(GL_EXTENSIONS);
  if (!has_extension(extensions, "GL_EXT_memory_object_fd")) stop("GL_EXT_memory_object_fd is missing");
  foveates = has_extension(extensions, "GL_QCOM_texture_foveated");
  std::string has;
  for (auto name : {"GL_OVR_multiview2", "GL_OVR_multiview_multisampled_render_to_texture", "GL_EXT_multisampled_render_to_texture",
                    "GL_QCOM_texture_foveated", "GL_EXT_shader_framebuffer_fetch", "GL_KHR_texture_compression_astc_ldr"})
    has += std::format(" {}{}", has_extension(extensions, name) ? "" : "NO ", std::string_view(name).substr(3));
  step("has" + has);
  for (auto format : {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM})
    for (std::uint32_t layers : {1u, 2u}) check_exchange(format, layers);
  step("pictures reach Vulkan as they were drawn (1216x1344, one and two layers, sRGB and not)");
}
}  // namespace

bool start() {
  static std::once_flag once;
  std::call_once(once, [] {
    const char* wish = environment::getenv("ENCORE_GLES");
    const std::string_view wanted(wish ? wish : "");
    if (wanted == "angle") {
      step("not asked for (ENCORE_GLES=angle)");
      return;
    }
    remembers = wanted != "native";
    if (remembers && !may_try()) {
      step(std::format("left alone: {} starts with it ended before a picture ({})", kTries, tries_file().string()));
      return;
    }
    const auto begin = std::chrono::steady_clock::now();
    try {
      if (remembers) note();
      try_all();
      on = true;
      settled(false);  // a Vulkan game may never use it; one that does is noted again at its first eye texture
      step(std::format("in use, after {} ms",
                       std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begin).count()));
    } catch (const std::exception& e) {
      step(std::string("not used, ANGLE instead: ") + e.what());
      settled(false);  // it said no, it did not crash: it may be asked again
      if (egl != EGL_NO_DISPLAY)
        if (auto end = reinterpret_cast<PFNEGLTERMINATEPROC>(proc("eglTerminate"))) end(egl);
      egl = EGL_NO_DISPLAY;
      abandon_native_gles_device();
    }
  });
  return on;
}
bool active() { return on; }
EGLDisplay display() { return egl; }
std::string report() { return steps; }

void* proc(const char* name) {
  if (!name || !egl_library || std::string_view(name).ends_with("ANGLE")) return nullptr;
  const bool of_egl = std::string_view(name).starts_with("egl");
  void* p = gles_library || of_egl ? bionic_symbol(of_egl ? egl_library : gles_library, name) : nullptr;
  if (!p && get_proc) p = reinterpret_cast<void*>(get_proc(name));
  return p;
}

Storage::~Storage() {
  const auto device = gpu_device_state().device;
  if (!device) return;
  try {
    native_gles::finish();
  } catch (...) {
  }
  if (srgb) vk.DestroyImage(device, srgb, nullptr);
  if (image) vk.DestroyImage(device, image, nullptr);
  if (memory) vk.FreeMemory(device, memory, nullptr);
}

std::shared_ptr<Storage> allocate(GLuint, GLenum target, const Shape& shape, std::string* error) {
  const auto device = gpu_device_state().device;
  auto out = std::make_shared<Storage>();
  out->shape = shape;
  if (on && remembers && !shown) note();
  int fd = -1;
  try {
    const auto format = gl_format(shape.format);
    if (!format) stop("a format that the two drivers do not share");
    const bool pair = shape.format == VK_FORMAT_R8G8B8A8_UNORM;
    out->image = make_image(shape, shape.format, pair ? VK_IMAGE_CREATE_ALIAS_BIT : 0);
    bool dedicated = false;
    const auto need = requirements(out->image, &dedicated);
    if (pair && !dedicated) {
      out->srgb = make_image(shape, VK_FORMAT_R8G8B8A8_SRGB, VK_IMAGE_CREATE_ALIAS_BIT);
      if (requirements(out->srgb).size != need.size) {
        vk.DestroyImage(device, out->srgb, nullptr);
        out->srgb = {};
      }
    }
    VkMemoryDedicatedAllocateInfo own{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, nullptr, out->image, {}};
    VkExportMemoryAllocateInfo exported{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, dedicated ? &own : nullptr,
                                        VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
    VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &exported, need.size,
                              vk.type(need.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
    check(vk.AllocateMemory(device, &info, nullptr, &out->memory), "vkAllocateMemory");
    for (auto image : {out->image, out->srgb})
      if (image) check(vk.BindImageMemory(device, image, out->memory, 0), "vkBindImageMemory");
    const VkMemoryGetFdInfoKHR get{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, nullptr, out->memory,
                                   VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
    check(vk.GetMemoryFdKHR(device, &get, &fd), "vkGetMemoryFdKHR");
    submit([&](VkCommandBuffer c) {
      for (auto image : {out->image, out->srgb})
        if (image) barrier(c, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, shape.levels, shape.layers);
    }, false, true);

    GLuint object = 0;
    gl_error();
    gl<PFNGLCREATEMEMORYOBJECTSEXTPROC>("glCreateMemoryObjectsEXT")(1, &object);
    if (dedicated) {
      const GLint yes = GL_TRUE;
      gl<PFNGLMEMORYOBJECTPARAMETERIVEXTPROC>("glMemoryObjectParameterivEXT")(object, GL_DEDICATED_MEMORY_OBJECT_EXT, &yes);
    }
    gl<PFNGLIMPORTMEMORYFDEXTPROC>("glImportMemoryFdEXT")(object, need.size, GL_HANDLE_TYPE_OPAQUE_FD_EXT, fd);
    fd = -1;  // OpenGL's now
    check_gl("glImportMemoryFdEXT");
    gl<PFNGLTEXPARAMETERIPROC>("glTexParameteri")(target, GL_TEXTURE_TILING_EXT, GL_OPTIMAL_TILING_EXT);
    if (target == GL_TEXTURE_2D_ARRAY)
      gl<PFNGLTEXSTORAGEMEM3DEXTPROC>("glTexStorageMem3DEXT")(target, GLsizei(shape.levels), format, GLsizei(shape.width),
                                                              GLsizei(shape.height), GLsizei(shape.layers), object, 0);
    else
      gl<PFNGLTEXSTORAGEMEM2DEXTPROC>("glTexStorageMem2DEXT")(target, GLsizei(shape.levels), format, GLsizei(shape.width),
                                                              GLsizei(shape.height), object, 0);
    const auto e = gl_error();
    gl<PFNGLDELETEMEMORYOBJECTSEXTPROC>("glDeleteMemoryObjectsEXT")(1, &object);  // the texture keeps the memory
    if (e != GL_NO_ERROR) stop(std::format("glTexStorageMem: GL error {:#x}", e));
    return out;
  } catch (const std::exception& e) {
    if (fd >= 0) ::close(fd);
    if (error) *error = std::format("{}x{}x{}: {}", shape.width, shape.height, shape.layers, e.what());
    return nullptr;
  }
}

bool copy(const Storage& from, bool as_srgb, VkImage to, VkExtent2D size, std::uint32_t levels, bool bottom_up,
          std::string* error) {
  try {
    const auto& shape = from.shape;
    const auto source = as_srgb && from.srgb ? from.srgb : from.image;
    const auto family = gpu_device_state().queue_family;
    levels = std::clamp(levels, 1u, shape.levels);
    submit([&](VkCommandBuffer c) {
      barrier(c, source, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, shape.levels, shape.layers,
              VK_QUEUE_FAMILY_EXTERNAL, family);
      barrier(c, to, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, levels, shape.layers);
      std::vector<VkImageBlit> regions(levels);
      for (std::uint32_t level = 0; level < levels; ++level) {
        const auto side = [&](std::uint32_t n) { return std::int32_t(std::max(1u, n >> level)); };
        auto& r = regions[level];
        r.srcSubresource = r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, shape.layers};
        r.srcOffsets[0] = {0, bottom_up ? side(shape.height) : 0, 0};
        r.srcOffsets[1] = {side(shape.width), bottom_up ? 0 : side(shape.height), 1};
        r.dstOffsets[1] = {side(size.width), side(size.height), 1};
      }
      const bool scaled = size.width != shape.width || size.height != shape.height;
      vk.CmdBlitImage(c, source, VK_IMAGE_LAYOUT_GENERAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, levels, regions.data(),
                      scaled ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
      barrier(c, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, levels, shape.layers);
      barrier(c, source, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, shape.levels, shape.layers, family,
              VK_QUEUE_FAMILY_EXTERNAL);
    });
    picture_shown();
    return true;
  } catch (const std::exception& e) {
    if (error) *error = e.what();
    return false;
  }
}

bool hand_over(std::string* error) {
  try {
    // the semaphore's wait holds back this and all that is submitted to the queue later
    submit([](VkCommandBuffer) {}, true, false);
    picture_shown();
    return true;
  } catch (const std::exception& e) {
    if (error) *error = e.what();
    return false;
  }
}
void finish() {
  std::lock_guard queue(gpu_device_state().queue_lock);
  std::lock_guard one(slots_lock);
  for (auto& s : slots) wait(s);
}

namespace {
std::mutex foveated_lock;
std::map<GLuint, int> foveated;  // a texture's level now
}  // namespace
void forget(GLuint texture) {
  std::lock_guard lock(foveated_lock);
  foveated.erase(texture);
}
void foveate(GLuint texture, std::uint32_t layers, int eye, int level, const std::array<Fov, 2>& eyes) {
  if (!on || !foveates || !texture || layers > 2 || (layers == 1 && (eye < 0 || eye > 1))) return;
  level = std::clamp(level, 0, int(std::size(kFoveation)) - 1);
  {
    std::lock_guard lock(foveated_lock);
    auto [it, first] = foveated.try_emplace(texture, 0);
    if (it->second == level) return;
    it->second = level;
  }
  static const auto parameters = reinterpret_cast<PFNGLTEXTUREFOVEATIONPARAMETERSQCOMPROC>(
      proc("glTextureFoveationParametersQCOM"));
  if (!parameters) return;
  const auto& f = kFoveation[level];
  const GLenum target = layers > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
  const auto bind = gl<PFNGLBINDTEXTUREPROC>("glBindTexture");
  const auto set = gl<PFNGLTEXPARAMETERFPROC>("glTexParameterf");
  GLint before = 0;
  gl<PFNGLGETINTEGERVPROC>("glGetIntegerv")(layers > 1 ? GL_TEXTURE_BINDING_2D_ARRAY : GL_TEXTURE_BINDING_2D, &before);
  bind(target, texture);
  if (level) {
    // it stays on for good once it is; "none" is then a least density of 1
    gl<PFNGLTEXPARAMETERIPROC>("glTexParameteri")(target, GL_TEXTURE_FOVEATED_FEATURE_BITS_QCOM,
                                                  GL_FOVEATION_ENABLE_BIT_QCOM | GL_FOVEATION_SCALED_BIN_METHOD_BIT_QCOM);
    for (std::uint32_t layer = 0; layer < layers; ++layer) {
      const auto p = focal_point(f, eyes[layers > 1 ? layer : std::uint32_t(eye)]);
      parameters(texture, layer, 0, p.x, p.y, p.gain_x, p.gain_y, p.area);
    }
  }
  set(target, GL_TEXTURE_FOVEATED_MIN_PIXEL_DENSITY_QCOM, f.least);
  bind(target, GLuint(before));
  static std::once_flag said;
  const auto e = gl_error();
  if (e != GL_NO_ERROR)
    log::warn("gles", "Foveation level {} of texture {}: GL error {:#x}", level, texture, e);
  else
    std::call_once(said, [&] { log::info("gles", "Foveation level {} on a {}-layer eye texture", level, layers); });
}
}  // namespace venture::gfx::native_gles
