// The exchange between OpenGL ES and Vulkan (files/src/runtime/gfx/native_gles.cpp), run on a PC with Mesa's two software drivers in the
// place of the headset's: tests/test_encore.py. What it cannot tell is whether Qualcomm's two agree on a picture's layout;
// the engine asks that of them itself, at each start, with the same code.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <string_view>
#include <vector>

#include "gfx/gpu_device_internal.h"
#include "gfx/native_gles.h"

namespace venture::gfx {
GpuDevice gpu;
GpuDevice& gpu_device_state() { return gpu; }
#define CHECK(x) \
  if (!(x)) { std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); std::exit(1); }
template <class T>
T vk(const char* name) {
  return reinterpret_cast<T>(gpu.get_instance_proc_addr(gpu.instance, name));
}
#define VK(name) vk<PFN_##name>(#name)
// Vulkan's half of the played fences (hybris.c): a descriptor given is closed, one asked for is of nothing, and a submission is
// done before it returns.
PFN_vkGetInstanceProcAddr real_instance_proc;
PFN_vkGetDeviceProcAddr real_device_proc;
PFN_vkQueueSubmit real_submit;
PFN_vkCreateSemaphore real_create_semaphore;
int given = 0, waited_for = 0, asked = 0;
VkResult VKAPI_CALL import_fd(VkDevice, const VkImportSemaphoreFdInfoKHR* info) {
  CHECK(info->flags == VK_SEMAPHORE_IMPORT_TEMPORARY_BIT && info->handleType == VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT);
  CHECK(::close(info->fd) == 0);
  ++given;
  return VK_SUCCESS;
}
VkResult VKAPI_CALL get_fd(VkDevice, const VkSemaphoreGetFdInfoKHR*, int* fd) {
  // as the headset's driver, until our layer has given it the submission
  if (++asked < 3) return VK_ERROR_OUT_OF_HOST_MEMORY;
  *fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
  return VK_SUCCESS;
}
VkResult VKAPI_CALL create_semaphore(VkDevice device, const VkSemaphoreCreateInfo* info, const VkAllocationCallbacks* a, VkSemaphore* out) {
  auto plain = *info;
  plain.pNext = nullptr;
  return real_create_semaphore(device, &plain, a, out);
}
VkResult VKAPI_CALL submit(VkQueue queue, std::uint32_t count, const VkSubmitInfo* info, VkFence fence) {
  CHECK(count == 1);
  auto plain = *info;
  waited_for += int(plain.waitSemaphoreCount);
  asked = 0;
  plain.waitSemaphoreCount = plain.signalSemaphoreCount = 0;
  const auto r = real_submit(queue, 1, &plain, fence);
  return r ? r : reinterpret_cast<PFN_vkQueueWaitIdle>(real_device_proc(gpu.device, "vkQueueWaitIdle"))(queue);
}
PFN_vkVoidFunction VKAPI_CALL device_proc(VkDevice device, const char* name) {
  const std::string_view n(name);
  if (n == "vkImportSemaphoreFdKHR") return reinterpret_cast<PFN_vkVoidFunction>(import_fd);
  if (n == "vkGetSemaphoreFdKHR") return reinterpret_cast<PFN_vkVoidFunction>(get_fd);
  if (n == "vkCreateSemaphore") {
    real_create_semaphore = reinterpret_cast<PFN_vkCreateSemaphore>(real_device_proc(device, name));
    return reinterpret_cast<PFN_vkVoidFunction>(create_semaphore);
  }
  if (n == "vkQueueSubmit") {
    real_submit = reinterpret_cast<PFN_vkQueueSubmit>(real_device_proc(device, name));
    return reinterpret_cast<PFN_vkVoidFunction>(submit);
  }
  return real_device_proc(device, name);
}
PFN_vkVoidFunction VKAPI_CALL instance_proc(VkInstance instance, const char* name) {
  const auto f = real_instance_proc(instance, name);
  if (std::string_view(name) != "vkGetDeviceProcAddr") return f;
  real_device_proc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(f);
  return reinterpret_cast<PFN_vkVoidFunction>(device_proc);
}
std::size_t open_files() {
  return std::size_t(std::distance(std::filesystem::directory_iterator("/proc/self/fd"), {}));
}
bool create_device_for_native_gles(std::string* error) {
  real_instance_proc =
      reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(dlopen("libvulkan.so.1", RTLD_NOW), "vkGetInstanceProcAddr"));
  gpu.get_instance_proc_addr = instance_proc;
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.apiVersion = VK_API_VERSION_1_1;
  VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app};
  if (VK(vkCreateInstance)(&ici, nullptr, &gpu.instance)) return *error = "instance", false;
  std::uint32_t n = 1;
  VK(vkEnumeratePhysicalDevices)(gpu.instance, &n, &gpu.physical_device);
  if (!n) return *error = "no device", false;
  const float one = 1;
  VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &one};
  const char* names[]{"VK_KHR_external_memory_fd"};
  VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &q, 0, nullptr, 1, names};
  if (VK(vkCreateDevice)(gpu.physical_device, &dci, nullptr, &gpu.device)) return *error = "device", false;
  VK(vkGetDeviceQueue)(gpu.device, 0, 0, &gpu.queue);
  return true;
}
void abandon_native_gles_device() { gpu.device = {}; }

// The picture `to` in the end, read back.
std::vector<std::uint8_t> read(VkImage image, std::uint32_t w, std::uint32_t h, std::uint32_t layer) {
  auto device = gpu.device;
  VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, w * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT};
  VkBuffer buffer;
  VK(vkCreateBuffer)(device, &bi, nullptr, &buffer);
  VkMemoryRequirements need;
  VK(vkGetBufferMemoryRequirements)(device, buffer, &need);
  VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, need.size, 0};
  VkDeviceMemory memory;
  CHECK(!VK(vkAllocateMemory)(device, &ai, nullptr, &memory));
  VK(vkBindBufferMemory)(device, buffer, memory, 0);
  VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  VkCommandPool pool;
  VK(vkCreateCommandPool)(device, &pi, nullptr, &pool);
  VkCommandBufferAllocateInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
  VkCommandBuffer c;
  VK(vkAllocateCommandBuffers)(device, &ci, &c);
  VkCommandBufferBeginInfo b{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  VK(vkBeginCommandBuffer)(c, &b);
  VkImageMemoryBarrier m{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1}};
  VK(vkCmdPipelineBarrier)(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &m);
  VkBufferImageCopy r{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1}, {}, {w, h, 1}};
  VK(vkCmdCopyImageToBuffer)(c, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &r);
  VK(vkEndCommandBuffer)(c);
  VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &c};
  VK(vkQueueSubmit)(gpu.queue, 1, &s, {});
  VK(vkQueueWaitIdle)(gpu.queue);
  void* p;
  VK(vkMapMemory)(device, memory, 0, VK_WHOLE_SIZE, 0, &p);
  auto* bytes = static_cast<std::uint8_t*>(p);
  return {bytes, bytes + w * h * 4};
}
int run() {
  const bool ok = std::getenv("ALL") ? native_gles::start_and_check_all() : native_gles::start();
  std::printf("%s", native_gles::report().c_str());
  CHECK(ok == native_gles::active());
  if (!ok) return 77;
  auto gl = []<class T>(T, const char* name) { return reinterpret_cast<T>(native_gles::proc(name)); };
#define GL(type, name) gl(PFN##type##PROC{}, #name)
  auto egl = native_gles::display();
  const EGLint wanted[]{EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE};
  const EGLint version[]{EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  EGLConfig config;
  EGLint n;
  CHECK(GL(EGLCHOOSECONFIG, eglChooseConfig)(egl, wanted, &config, 1, &n) && n);
  auto context = GL(EGLCREATECONTEXT, eglCreateContext)(egl, config, EGL_NO_CONTEXT, version);
  CHECK(GL(EGLMAKECURRENT, eglMakeCurrent)(egl, EGL_NO_SURFACE, EGL_NO_SURFACE, context));

  const std::uint32_t w = 64, h = 48;
  GLuint texture, framebuffer;
  GL(GLGENTEXTURES, glGenTextures)(1, &texture);
  GL(GLBINDTEXTURE, glBindTexture)(GL_TEXTURE_2D_ARRAY, texture);
  std::string why;
  auto storage = native_gles::allocate(texture, GL_TEXTURE_2D_ARRAY, {w, h, 2, 1, VK_FORMAT_R8G8B8A8_UNORM}, &why);
  CHECK(storage && storage->srgb);
  const auto note = std::filesystem::path(std::getenv("DATA")) / "own-gles.tries";
  CHECK(std::filesystem::exists(note) == !std::getenv("ALL"));  // a crash from here on would be remembered
  CHECK(native_gles::drawn_into(1) && native_gles::drawn_into(2));
  GL(GLGENFRAMEBUFFERS, glGenFramebuffers)(1, &framebuffer);
  GL(GLBINDFRAMEBUFFER, glBindFramebuffer)(GL_FRAMEBUFFER, framebuffer);
  // SteamVR's side
  VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, nullptr, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_R8G8B8A8_SRGB, {w, h, 1}, 1, 2,
                       VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT};
  VkImage to;
  CHECK(!VK(vkCreateImage)(gpu.device, &ii, nullptr, &to));
  VkMemoryRequirements need;
  VK(vkGetImageMemoryRequirements)(gpu.device, to, &need);
  VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, need.size, 0};
  VkDeviceMemory memory;
  CHECK(!VK(vkAllocateMemory)(gpu.device, &ai, nullptr, &memory));
  VK(vkBindImageMemory)(gpu.device, to, memory, 0);
  // more frames than there are command buffers, each another colour below a black upper half
  const auto files = open_files();
  const int before = given;
  for (int frame = 0; frame < 40; ++frame) {
    const auto shade = std::uint8_t(100 + frame);
    for (int layer = 0; layer < 2; ++layer) {
      GL(GLFRAMEBUFFERTEXTURELAYER, glFramebufferTextureLayer)(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, texture, 0, layer);
      GL(GLDISABLE, glDisable)(GL_SCISSOR_TEST);
      GL(GLCLEARCOLOR, glClearColor)(0, 0, 0, 1);
      GL(GLCLEAR, glClear)(GL_COLOR_BUFFER_BIT);
      GL(GLENABLE, glEnable)(GL_SCISSOR_TEST);
      GL(GLSCISSOR, glScissor)(0, 0, w, h / 2);  // OpenGL's lower half
      GL(GLCLEARCOLOR, glClearColor)(layer ? 0 : shade / 255.f, layer ? shade / 255.f : 0, 0, 1);
      GL(GLCLEAR, glClear)(GL_COLOR_BUFFER_BIT);
    }
    CHECK(native_gles::copy(*storage, true, to, {w, h}, 1, true, &why));
    if (frame % 13 == 0)
      for (std::uint32_t layer = 0; layer < 2; ++layer) {
        const auto p = read(to, w, h, layer);
        const auto* top = &p[4 * (w * 3 + 5)];
        const auto* bottom = &p[4 * (w * (h - 3) + 5)];
        CHECK(top[0] == 0 && top[1] == 0);        // the upper half is at the top for SteamVR
        CHECK(bottom[layer] == shade);            // the bytes as they were: encoded colours stay as they are
        CHECK(bottom[1 - layer] == 0);
        VK(vkQueueWaitIdle)(gpu.queue);
      }
  }
  CHECK(native_gles::hand_over(&why));
  CHECK(given == before + 41 && waited_for == given && open_files() == files);  // each waits for OpenGL's; no descriptor is left
  CHECK(!std::filesystem::exists(note));  // pictures were shown
  native_gles::foveate(texture, 2, -1, 2, {{{-.8f, .7f, .8f, -.8f}, {-.7f, .8f, .8f, -.8f}}});  // (Mesa has none: nothing happens)
  CHECK(GL(GLGETERROR, glGetError)() == GL_NO_ERROR);
  native_gles::finish();
  CHECK(!native_gles::proc("glReleaseTexturesANGLE") && native_gles::proc("glCopyImageSubData"));
  std::printf("OK\n");
  std::fflush(stdout);
  std::_Exit(0);
}
}  // namespace venture::gfx
int main() { return venture::gfx::run(); }
