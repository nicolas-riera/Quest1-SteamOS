// The exchange between OpenGL ES and Vulkan (files/src/runtime/gfx/native_gles.cpp), run on a PC with Mesa's two software drivers in the
// place of the headset's: tests/test_encore.py. What it cannot tell is whether Qualcomm's two agree on a picture's layout;
// the engine asks that of them itself, at each start, with the same code.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <string_view>
#include <vector>

#include "gfx/gpu_device_internal.h"
#include <vulkan/vulkan_android.h>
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
// Vulkan's half of the played fences (hybris.c): a descriptor given is closed, and a submission is
// done before it returns.
PFN_vkGetInstanceProcAddr real_instance_proc;
PFN_vkGetDeviceProcAddr real_device_proc;
PFN_vkQueueSubmit real_submit;
int given = 0, waited_for = 0;
VkResult VKAPI_CALL import_fd(VkDevice, const VkImportSemaphoreFdInfoKHR* info) {
  CHECK(info->flags == VK_SEMAPHORE_IMPORT_TEMPORARY_BIT && info->handleType == VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT);
  CHECK(::close(info->fd) == 0);
  ++given;
  return VK_SUCCESS;
}
VkResult VKAPI_CALL submit(VkQueue queue, std::uint32_t count, const VkSubmitInfo* info, VkFence fence) {
  CHECK(count == 1);
  auto plain = *info;
  waited_for += int(plain.waitSemaphoreCount);
  CHECK(!plain.signalSemaphoreCount);
  plain.waitSemaphoreCount = 0;
  const auto r = real_submit(queue, 1, &plain, fence);
  return r ? r : reinterpret_cast<PFN_vkQueueWaitIdle>(real_device_proc(gpu.device, "vkQueueWaitIdle"))(queue);
}
// Gralloc, played with GRALLOC=1: a buffer is memory that Vulkan exports, which each side then imports as what it takes for one.
struct Buffer {
  std::uint64_t before[2]{};  // (the window buffer is not at the start of the real one either)
  std::uint32_t mark = 0x5f626672, layers = 0;
  std::uint32_t width = 0, height = 0, format = 0;
  bool srgb = false;
  VkDeviceMemory memory{};
  VkDeviceSize size = 0;
  std::uint32_t type = 0;
  struct {
    int version = 12, fds = 2, ints = 4, data[6]{-1, -1, 0x676d736d, 0x08000000};
  } handle;
};
int buffers = 0, images = 0;
PFN_vkCreateImage real_create_image;
PFN_vkAllocateMemory real_allocate;
VkFormat vulkan_format(std::uint32_t gralloc) {
  return gralloc == 1 ? VK_FORMAT_R8G8B8A8_UNORM : gralloc == 0x16 ? VK_FORMAT_R16G16B16A16_SFLOAT : VK_FORMAT_A2B10G10R10_UNORM_PACK32;
}
VkResult VKAPI_CALL create_image(VkDevice device, const VkImageCreateInfo* info, const VkAllocationCallbacks* a, VkImage* out) {
  auto external = VkExternalMemoryImageCreateInfo{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr,
                                                  VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
  auto plain = *info;
  if (plain.pNext) plain.pNext = &external;
  return real_create_image(device, &plain, a, out);
}
VkResult VKAPI_CALL allocate_memory(VkDevice device, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* a, VkDeviceMemory* out) {
  for (auto* n = static_cast<const VkBaseInStructure*>(info->pNext); n; n = n->pNext)
    if (n->sType == VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID) {
      const auto* b = reinterpret_cast<const Buffer*>(reinterpret_cast<const VkImportAndroidHardwareBufferInfoANDROID*>(n)->buffer);
      CHECK(info->allocationSize == b->size);
      const VkImportMemoryFdInfoKHR in{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, nullptr, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
                                       ::dup(b->handle.data[0])};
      const VkMemoryAllocateInfo plain{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &in, b->size, b->type};
      return real_allocate(device, &plain, a, out);
    }
  return real_allocate(device, info, a, out);
}
VkResult VKAPI_CALL buffer_properties(VkDevice, const AHardwareBuffer* buffer, VkAndroidHardwareBufferPropertiesANDROID* out) {
  const auto* b = reinterpret_cast<const Buffer*>(buffer);
  out->allocationSize = b->size;
  out->memoryTypeBits = 1u << b->type;
  return VK_SUCCESS;
}
template <class T>
T own_gl(const char* name) {
  return reinterpret_cast<T>(native_gles::proc(name));
}
extern "C" __attribute__((visibility("default"))) int AHardwareBuffer_allocate(const std::uint32_t* wanted, void** out) {
  auto* b = new Buffer;
  b->width = wanted[0], b->height = wanted[1], b->layers = wanted[2], b->format = wanted[3];
  VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr,
                                           VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external, 0, VK_IMAGE_TYPE_2D, vulkan_format(b->format),
                         {b->width, b->height, 1}, 1, b->layers, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                             VK_IMAGE_USAGE_TRANSFER_DST_BIT};
  VkImage image;
  CHECK(!VK(vkCreateImage)(gpu.device, &info, nullptr, &image));
  VkMemoryRequirements need;
  VK(vkGetImageMemoryRequirements)(gpu.device, image, &need);
  VK(vkDestroyImage)(gpu.device, image, nullptr);
  b->size = need.size;
  while (!(need.memoryTypeBits & (1u << b->type))) ++b->type;
  const VkExportMemoryAllocateInfo exported{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, nullptr, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
  const VkMemoryAllocateInfo memory{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &exported, b->size, b->type};
  CHECK(!real_allocate(gpu.device, &memory, nullptr, &b->memory));
  const VkMemoryGetFdInfoKHR get{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, nullptr, b->memory, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT};
  CHECK(!reinterpret_cast<PFN_vkGetMemoryFdKHR>(real_device_proc(gpu.device, "vkGetMemoryFdKHR"))(gpu.device, &get, &b->handle.data[0]));
  ++buffers;
  *out = b;
  return 0;
}
extern "C" __attribute__((visibility("default"))) void AHardwareBuffer_release(void* buffer) {
  auto* b = static_cast<Buffer*>(buffer);
  ::close(b->handle.data[0]);
  VK(vkFreeMemory)(gpu.device, b->memory, nullptr);
  --buffers;
  delete b;
}
extern "C" __attribute__((visibility("default"))) const void* AHardwareBuffer_getNativeHandle(const void* buffer) {
  return &static_cast<const Buffer*>(buffer)->handle;
}
extern "C" __attribute__((visibility("default"))) void* eglCreateImageKHR(EGLDisplay, EGLContext, EGLenum target, void* native, const EGLint* a) {
  CHECK(target == EGL_NATIVE_BUFFER_ANDROID);
  auto* b = reinterpret_cast<Buffer*>(static_cast<char*>(native) - offsetof(Buffer, mark));
  b->srgb = false;
  for (; *a != EGL_NONE; a += 2) b->srgb |= a[0] == EGL_GL_COLORSPACE_KHR && a[1] == EGL_GL_COLORSPACE_SRGB_KHR;
  ++images;
  return b;
}
extern "C" __attribute__((visibility("default"))) EGLBoolean eglDestroyImageKHR(EGLDisplay, void*) { return --images, EGL_TRUE; }
extern "C" __attribute__((visibility("default"))) void glEGLImageTargetTexture2DOES(GLenum target, void* image) {
  const auto* b = static_cast<const Buffer*>(image);
  const GLenum format = b->format == 1 ? (b->srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8) : b->format == 0x16 ? GL_RGBA16F : GL_RGB10_A2;
  GLuint object;
  own_gl<PFNGLCREATEMEMORYOBJECTSEXTPROC>("glCreateMemoryObjectsEXT")(1, &object);
  own_gl<PFNGLIMPORTMEMORYFDEXTPROC>("glImportMemoryFdEXT")(object, b->size, GL_HANDLE_TYPE_OPAQUE_FD_EXT, ::dup(b->handle.data[0]));
  if (target == GL_TEXTURE_2D_ARRAY)
    own_gl<PFNGLTEXSTORAGEMEM3DEXTPROC>("glTexStorageMem3DEXT")(target, 1, format, GLsizei(b->width), GLsizei(b->height), GLsizei(b->layers), object, 0);
  else
    own_gl<PFNGLTEXSTORAGEMEM2DEXTPROC>("glTexStorageMem2DEXT")(target, 1, format, GLsizei(b->width), GLsizei(b->height), object, 0);
  own_gl<PFNGLDELETEMEMORYOBJECTSEXTPROC>("glDeleteMemoryObjectsEXT")(1, &object);
}
PFN_vkVoidFunction VKAPI_CALL device_proc(VkDevice device, const char* name) {
  const std::string_view n(name);
  if (std::getenv("GRALLOC")) {
    if (n == "vkGetAndroidHardwareBufferPropertiesANDROID") return reinterpret_cast<PFN_vkVoidFunction>(buffer_properties);
    if (n == "vkCreateImage") {
      real_create_image = reinterpret_cast<PFN_vkCreateImage>(real_device_proc(device, name));
      return reinterpret_cast<PFN_vkVoidFunction>(create_image);
    }
    if (n == "vkAllocateMemory") {
      real_allocate = reinterpret_cast<PFN_vkAllocateMemory>(real_device_proc(device, name));
      return reinterpret_cast<PFN_vkVoidFunction>(allocate_memory);
    }
  }
  if (n == "vkImportSemaphoreFdKHR") return reinterpret_cast<PFN_vkVoidFunction>(import_fd);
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
    CHECK(native_gles::copy(*storage, true, to, VK_FORMAT_R8G8B8A8_SRGB, {w, h}, 1, true, &why));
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
  // two pictures of a frame in one submission, into the two layers of one image, and OpenXR's way: the same pass in another's command buffer
  {
    GLuint names[2];
    GL(GLGENTEXTURES, glGenTextures)(2, names);
    std::shared_ptr<native_gles::Storage> eyes[2];
    GL(GLDISABLE, glDisable)(GL_SCISSOR_TEST);
    for (int i = 0; i < 2; ++i) {
      GL(GLBINDTEXTURE, glBindTexture)(GL_TEXTURE_2D, names[i]);
      eyes[i] = native_gles::allocate(names[i], GL_TEXTURE_2D, {w, h, 1, 1, i ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM}, &why);
      CHECK(eyes[i]);
      GL(GLFRAMEBUFFERTEXTURE2D, glFramebufferTexture2D)(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, names[i], 0);
      GL(GLCLEARCOLOR, glClearColor)(64 / 255.f, 0, 0, 1);
      GL(GLCLEAR, glClear)(GL_COLOR_BUFFER_BIT);
    }
    const int fences = given;
    native_gles::begin_batch();
    for (std::uint32_t i = 0; i < 2; ++i) CHECK(native_gles::copy(*eyes[i], false, to, VK_FORMAT_R8G8B8A8_SRGB, {w, h}, 1, true, &why, i));
    CHECK(given == fences && native_gles::end_batch(&why) && given == fences + 1);
    for (std::uint32_t i = 0; i < 2; ++i) {
      const auto p = read(to, w, h, i);
      CHECK(p[0] > 134 && p[0] < 140 && p[1] == 0);  // light of 64: made sRGB from the one, and the other's own bytes
    }
    // (the pass alone in a command buffer that somebody else submits)
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool pool;
    VK(vkCreateCommandPool)(gpu.device, &pi, nullptr, &pool);
    VkCommandBufferAllocateInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer c;
    VK(vkAllocateCommandBuffers)(gpu.device, &ci, &c);
    VkCommandBufferBeginInfo b{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VK(vkBeginCommandBuffer)(c, &b);
    const VkImage both[]{storage->image, storage->image}, stranger[]{to};
    CHECK(!native_gles::record_copy(c, stranger, 0, 1, to, VK_FORMAT_R8G8B8A8_SRGB, {w, h}, true, &why));
    CHECK(native_gles::record_copy(c, both, 0, 2, to, VK_FORMAT_R8G8B8A8_SRGB, {w, h}, true, &why));
    VK(vkEndCommandBuffer)(c);
    VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &c};
    VK(vkQueueSubmit)(gpu.queue, 1, &s, {});
    VK(vkQueueWaitIdle)(gpu.queue);
    for (std::uint32_t layer = 0; layer < 2; ++layer) {  // the last frame's shade of 139, light here and made sRGB
      const auto p = read(to, w, h, layer);
      const auto* bottom = &p[4 * (w * (h - 3) + 5)];
      CHECK(p[0] == 0 && p[1] == 0 && bottom[layer] > 190 && bottom[layer] < 198 && bottom[1 - layer] == 0);
    }
    GL(GLDELETETEXTURES, glDeleteTextures)(2, names);
    GL(GLFINISH, glFinish)();
  }
  CHECK(native_gles::hand_over(&why));
  CHECK(given == before + 42 && waited_for == given && open_files() == files);  // each waits for OpenGL's; no descriptor is left
  CHECK(!std::filesystem::exists(note));  // pictures were shown
  native_gles::foveate(texture, 2, -1, 2, {{{-.8f, .7f, .8f, -.8f}, {-.7f, .8f, .8f, -.8f}}});  // (Mesa has none: nothing happens)
  CHECK(GL(GLGETERROR, glGetError)() == GL_NO_ERROR);
  native_gles::forget_images(&to, 1);
  native_gles::finish();
  storage.reset();
  CHECK(buffers == 0 && images == 0);  // and none of gralloc's
  CHECK(!native_gles::proc("glReleaseTexturesANGLE") && native_gles::proc("glCopyImageSubData"));
  std::printf("OK\n");
  std::fflush(stdout);
  std::_Exit(0);
}
}  // namespace venture::gfx
int main() { return venture::gfx::run(); }
