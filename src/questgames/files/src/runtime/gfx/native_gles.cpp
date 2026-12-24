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
#include <thread>
#include <utility>
#include <vector>

#include "common/environment.h"
#include "common/log.h"
#include "common/paths.h"
#include "gfx/native_gles_internal.h"
#include "gfx/native_gles_rules.h"

namespace venture::gfx::native_gles {
namespace {
void* egl_library = nullptr;
void* gles_library = nullptr;
void* (*bionic_symbol)(void*, const char*) = nullptr;
PFNEGLGETPROCADDRESSPROC get_proc = nullptr;
EGLDisplay egl = EGL_NO_DISPLAY;
bool on = false, remembers = false, all_checks = false;
Found found;
std::string steps;

}  // namespace
void step(const std::string& text) {
  steps += "  " + text + "\n";
  log::info("gles", "Own driver: {}", text);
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
Calls vk;
Ways ways;
Waited waited;
PFN_vkVoidFunction device_call(const char* name) {
  auto& gpu = gpu_device_state();
  const auto get = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gpu.get_instance_proc_addr(gpu.instance, "vkGetDeviceProcAddr"));
  return get ? get(gpu.device, name) : nullptr;
}
void Calls::load() {
#define X(name) \
  if (!(name = reinterpret_cast<PFN_vk##name>(device_call("vk" #name)))) stop("vk" #name " is missing");
  ENCORE_DEVICE_CALLS(X)
#undef X
  auto& gpu = gpu_device_state();
  reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
      gpu.get_instance_proc_addr(gpu.instance, "vkGetPhysicalDeviceMemoryProperties"))(gpu.physical_device, &memory);
}
std::uint32_t Calls::type(std::uint32_t bits, VkMemoryPropertyFlags wanted) const {
  for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i)
    if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
  stop("no memory type fits");
}
namespace {
GLenum gl_format(VkFormat f) {
  switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM: return GL_RGBA8;
    case VK_FORMAT_R8G8B8A8_SRGB: return GL_SRGB8_ALPHA8;
    case VK_FORMAT_R16G16B16A16_SFLOAT: return GL_RGBA16F;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return GL_RGB10_A2;
    default: return 0;
  }
}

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
  if (ways.drawn_fd) {
    static const auto create = gl<PFNEGLCREATESYNCKHRPROC>("eglCreateSyncKHR");
    static const auto destroy = gl<PFNEGLDESTROYSYNCKHRPROC>("eglDestroySyncKHR");
    static const auto dup = gl<PFNEGLDUPNATIVEFENCEFDANDROIDPROC>("eglDupNativeFenceFDANDROID");
    static const auto flush = gl<PFNGLFLUSHPROC>("glFlush");
    if (const auto sync = create(egl, EGL_SYNC_NATIVE_FENCE_ANDROID, nullptr); sync != EGL_NO_SYNC_KHR) {
      flush();  // the descriptor exists from the flush on
      const int fd = dup(egl, sync);
      destroy(egl, sync);
      if (fd >= 0) return fd;
    }
  }
  gl<PFNGLFINISHPROC>("glFinish")();  // no descriptor: then it is done before anybody goes on
  return -1;
}
// The end of what was just submitted, as a descriptor; -1: there is none, wait for the fence.
//
// The driver makes it while it takes the submission, and answers VK_ERROR_OUT_OF_HOST_MEMORY until then (read in
// vulkan.msm8998.so: no object, -1). Our own layer hands submissions to the driver on a thread of its own
// (src/vklayer-steamvr/quest1_compat_submit.c), so vkQueueSubmit has returned a little earlier: found on the headset,
// 2026-12-24. Asking again changes nothing in the driver.
int done_descriptor(VkSemaphore done) {
  using Clock = std::chrono::steady_clock;
  const auto begin = Clock::now();
  for (int tries = 0;; ++tries) {
    int fd = -1;
    const VkSemaphoreGetFdInfoKHR out{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, nullptr, done,
                                      VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT};
    const auto r = vk.GetSemaphoreFdKHR(gpu_device_state().device, &out, &fd);
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
    if (r == VK_SUCCESS) {
      waited.again += tries > 0;
      waited.worst_ms = std::max(waited.worst_ms, ms);
      return fd;
    }
    if (r != VK_ERROR_OUT_OF_HOST_MEMORY || ms > 100) return -1;
    std::this_thread::sleep_for(std::chrono::microseconds(50));
  }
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
}  // namespace
void barrier(VkCommandBuffer c, VkImage image, VkImageLayout from, VkImageLayout to, std::uint32_t levels,
             std::uint32_t layers, std::uint32_t from_family, std::uint32_t to_family) {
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
void submit(const std::function<void(VkCommandBuffer)>& record, bool after_drawing, bool gl_waits, bool wait_here) {
  auto& gpu = gpu_device_state();
  std::lock_guard queue(gpu.queue_lock);  // always before slots_lock: VrApi's callers hold it already
  std::lock_guard one(slots_lock);
  auto& s = slots[next_slot++ % slots.size()];
  wait(s);
  bool waits = false;
  if (after_drawing) {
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
  const bool descriptor = gl_waits && !wait_here && ways.done_fd;
  info.signalSemaphoreCount = descriptor;
  info.pSignalSemaphores = &s.done;
  check(vk.QueueSubmit(gpu.queue, 1, &info, s.fence), "vkQueueSubmit");
  s.pending = true;
  if (descriptor) {
    if (const int fd = done_descriptor(s.done); fd >= 0) return wait_in_gl(fd);
    ways.done_fd = false;  // (this slot's semaphore is never used again)
    log::warn("gles", "Vulkan gives no descriptor of its work: the CPU waits for it from now on");
  }
  if (gl_waits || wait_here) wait(s);
}
namespace {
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
  info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
               VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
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
  if (on && noted && ++shown >= 30) settled(true);
}
std::string contents(const std::filesystem::path& file) {
  std::ifstream in(file);
  return {std::istreambuf_iterator<char>(in), {}};
}
std::filesystem::path found_file() { return paths::data_dir() / "own-gles.found"; }
bool may_try() {
  before = read_tries(contents(tries_file()), engine_id()).count;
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
  vk.load();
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
  std::string has;
  for (auto name : {"GL_OVR_multiview2", "GL_OVR_multiview_multisampled_render_to_texture", "GL_EXT_multisampled_render_to_texture",
                    "GL_QCOM_texture_foveated", "GL_EXT_shader_framebuffer_fetch", "GL_KHR_texture_compression_astc_ldr"})
    has += std::format(" {}{}", has_extension(extensions, name) ? "" : "NO ", std::string_view(name).substr(3));
  step("has" + has);
  const auto kept = all_checks ? std::nullopt : read_found(contents(found_file()), engine_id());
  if (kept) {
    found = *kept;
    ways = {found.drawn_fd, found.done_fd};
    check_shortly();
  } else {
    check_everything(found);
    paths::atomic_write(found_file(), write_found(found, engine_id()));
  }
  step(std::format("order kept by {} and {}; a game draws {}; foveation {}", ways.drawn_fd ? "a sync file" : "glFinish",
                   ways.done_fd ? "a sync file" : "a CPU wait",
                   found.layered && found.single ? "into the shared memory" : found.layered || found.single ? "partly into the shared memory"
                                                                                                    : "into its own, which is copied",
                   found.foveated ? "on" : "off"));
}
}  // namespace

bool start_and_check_all() {
  all_checks = true;
  return start();
}
bool drawn_into(std::uint32_t layers) { return layers > 1 ? found.layered : found.single; }
bool start() {
  static std::once_flag once;
  std::call_once(once, [] {
    const char* wish = environment::getenv("ENCORE_GLES");
    const std::string_view wanted(wish ? wish : "");
    if (wanted == "angle") {
      step("not asked for (ENCORE_GLES=angle)");
      return;
    }
    remembers = wanted != "native" && !all_checks;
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

void* bionic(const char* library, const char* name) {
  static const auto open = [] {
    void* hybris = dlopen("libhybris-common.so.1", RTLD_NOW | RTLD_LOCAL);
    return hybris ? reinterpret_cast<void* (*)(const char*, int)>(dlsym(hybris, "android_dlopen")) : nullptr;
  }();
  void* handle = open && bionic_symbol ? open(library, RTLD_NOW) : nullptr;
  return handle ? bionic_symbol(handle, name) : nullptr;
}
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
GLenum foveate_now(GLuint texture, std::uint32_t layers, int eye, int level, const std::array<Fov, 2>& eyes) {
  const auto& f = kFoveation[level];
  const GLenum target = layers > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
  const auto bind = gl<PFNGLBINDTEXTUREPROC>("glBindTexture");
  GLint before_it = 0;
  gl<PFNGLGETINTEGERVPROC>("glGetIntegerv")(layers > 1 ? GL_TEXTURE_BINDING_2D_ARRAY : GL_TEXTURE_BINDING_2D, &before_it);
  bind(target, texture);
  if (level) {
    // it stays on for good once it is; "none" is then a least density of 1
    gl<PFNGLTEXPARAMETERIPROC>("glTexParameteri")(target, GL_TEXTURE_FOVEATED_FEATURE_BITS_QCOM,
                                                  GL_FOVEATION_ENABLE_BIT_QCOM | GL_FOVEATION_SCALED_BIN_METHOD_BIT_QCOM);
    const auto set = gl<PFNGLTEXTUREFOVEATIONPARAMETERSQCOMPROC>("glTextureFoveationParametersQCOM");
    for (std::uint32_t layer = 0; layer < layers; ++layer) {
      const auto p = focal_point(f, eyes[layers > 1 ? layer : std::uint32_t(eye)]);
      set(texture, layer, 0, p.x, p.y, p.gain_x, p.gain_y, p.area);
    }
  }
  gl<PFNGLTEXPARAMETERFPROC>("glTexParameterf")(target, GL_TEXTURE_FOVEATED_MIN_PIXEL_DENSITY_QCOM, f.least);
  bind(target, GLuint(before_it));
  return gl_error();
}
void foveate(GLuint texture, std::uint32_t layers, int eye, int level, const std::array<Fov, 2>& eyes) {
  if (!on || !found.foveated || !texture || layers > 2 || (layers == 1 && (eye < 0 || eye > 1))) return;
  level = std::clamp(level, 0, int(std::size(kFoveation)) - 1);
  {
    std::lock_guard lock(foveated_lock);
    auto [it, first] = foveated.try_emplace(texture, 0);
    if (it->second == level) return;
    it->second = level;
  }
  static std::once_flag said;
  if (const auto e = foveate_now(texture, layers, eye, level, eyes); e != GL_NO_ERROR)
    log::warn("gles", "Foveation level {} of texture {}: GL error {:#x}", level, texture, e);
  else
    std::call_once(said, [&] { log::info("gles", "Foveation level {} on a {}-layer eye texture", level, layers); });
}
}  // namespace venture::gfx::native_gles
