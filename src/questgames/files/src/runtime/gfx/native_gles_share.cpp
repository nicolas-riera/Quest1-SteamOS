// One picture for OpenGL ES and Vulkan: who allocates it, and in which layout both see it.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// This GPU compresses RGBA8 (UBWC), which is much of what a game's speed rests on: most of a frame is memory traffic. Each of the two
// drivers decides by its own rules whether a picture is, and with GL_EXT_memory_object they decided differently: Vulkan
// compressed, OpenGL did not, and the picture was black (headset, 2026-12-24; Steam's ANGLE had met the same between two Vulkan
// images, docs/steam-gpu.md, 2026-12-15). A gralloc buffer says itself what it is, and is what Android gave these games. So:
// several ways, the best first, each tried on the real drivers (native_gles_check.cpp), and the first that is right is used.
#include <unistd.h>

#include <cstring>
#include <utility>

#include "gfx/native_gles_internal.h"
#include <vulkan/vulkan_android.h>

namespace venture::gfx::native_gles {
std::array<int, 8> sharing{};

int format_index(VkFormat f) {
  switch (f) {
    case VK_FORMAT_R8G8B8A8_SRGB: return 0;
    case VK_FORMAT_R8G8B8A8_UNORM: return 1;
    case VK_FORMAT_R16G16B16A16_SFLOAT: return 2;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return 3;
    default: return -1;
  }
}
int way_for(const Shape& shape) {
  const int format = format_index(shape.format);
  return format < 0 ? -1 : sharing[std::size_t(format + (shape.layers > 1 ? 4 : 0))];
}
namespace {
constexpr GLenum kGlFormats[] = {GL_SRGB8_ALPHA8, GL_RGBA8, GL_RGBA16F, GL_RGB10_A2};
constexpr std::uint32_t kGrallocFormats[] = {1, 1, 0x16, 0x2b};  // AHARDWAREBUFFER_FORMAT_R8G8B8A8, R16G16B16A16_FLOAT, R10G10B10A2

VkImage make_image(const Shape& shape, VkFormat format, VkImageCreateFlags flags, VkImageUsageFlags more,
                   VkExternalMemoryHandleTypeFlagBits kind) {
  VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, nullptr, VkExternalMemoryHandleTypeFlags(kind)};
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external};
  info.flags = flags;
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = format;
  info.extent = {shape.width, shape.height, 1};
  info.mipLevels = shape.levels;
  info.arrayLayers = shape.layers;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT | more;
  VkImage image{};
  check(vk.CreateImage(gpu_device_state().device, &info, nullptr, &image), "vkCreateImage");
  return image;
}

// --- a gralloc buffer (NDK's AHardwareBuffer; libnativewindow through libhybris, as in src/vklayer-steamvr/quest1_scanout.c)
struct Description {
  std::uint32_t width, height, layers, format;
  std::uint64_t usage;
  std::uint32_t stride = 0, reserved0 = 0;
  std::uint64_t reserved1 = 0;
};
struct NativeHandle {
  int version, fds, ints, data[1];
};
struct Gralloc {
  int (*allocate)(const Description*, AHardwareBuffer**);
  void (*release)(AHardwareBuffer*);
  const NativeHandle* (*handle)(const AHardwareBuffer*);
  PFN_vkGetAndroidHardwareBufferPropertiesANDROID properties;
};
const Gralloc& gralloc() {
  static const Gralloc g = [] {
    const char* library = "libnativewindow.so";
    return Gralloc{reinterpret_cast<decltype(Gralloc::allocate)>(bionic(library, "AHardwareBuffer_allocate")),
                   reinterpret_cast<decltype(Gralloc::release)>(bionic(library, "AHardwareBuffer_release")),
                   reinterpret_cast<decltype(Gralloc::handle)>(bionic(library, "AHardwareBuffer_getNativeHandle")),
                   reinterpret_cast<PFN_vkGetAndroidHardwareBufferPropertiesANDROID>(
                       device_call("vkGetAndroidHardwareBufferPropertiesANDROID"))};
  }();
  if (!g.allocate || !g.release || !g.properties) stop("no gralloc buffers here");
  return g;
}
// What Qualcomm's EGL takes is the ANativeWindowBuffer inside: it begins with a mark.
void* window_buffer(AHardwareBuffer* buffer) {
  for (std::size_t at = 0; at < 64; at += 8) {
    std::uint32_t mark;
    std::memcpy(&mark, reinterpret_cast<char*>(buffer) + at, 4);
    if (mark == 0x5f626672) return reinterpret_cast<char*>(buffer) + at;  // "_bfr"
  }
  stop("no ANativeWindowBuffer in a gralloc buffer");
}
void from_gralloc(Storage& out, GLenum target, int format, const Sharing& way) {
  const auto& shape = out.shape;
  if (shape.levels != 1) stop("a gralloc buffer has one level");
  const auto device = gpu_device_state().device;
  const auto& g = gralloc();
  constexpr std::uint64_t kSampled = 1ull << 8, kDrawn = 1ull << 9, kCompressed = 1ull << 28;  // (VENDOR_0, Qualcomm's: UBWC)
  const Description wanted{shape.width, shape.height, shape.layers, kGrallocFormats[format],
                           kSampled | kDrawn | (way.compressed ? kCompressed : 0)};
  AHardwareBuffer* buffer = nullptr;
  if (const int e = g.allocate(&wanted, &buffer); e || !buffer) stop(std::format("AHardwareBuffer_allocate: {}", e));
  out.buffer = std::shared_ptr<void>(buffer, [release = g.release](void* b) { release(static_cast<AHardwareBuffer*>(b)); });
  if (const auto* h = g.handle ? g.handle(buffer) : nullptr; h && h->fds >= 1 && h->fds + h->ints >= 4) {
    // private_handle_t: a descriptor, one of its metadata, a mark, flags
    out.about = std::format("{:.1f} MB, {}", double(lseek(h->data[0], 0, SEEK_END)) / 1e6,
                            h->data[h->fds + 1] & 0x08000000 ? "compressed" : "not compressed");
  }

  VkAndroidHardwareBufferPropertiesANDROID properties{VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
  check(g.properties(device, buffer, &properties), "vkGetAndroidHardwareBufferPropertiesANDROID");
  const auto import = [&](VkFormat f, VkImage& image, VkDeviceMemory& memory) {
    image = make_image(shape, f, way.any_format ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0, 0,
                       VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID);
    const VkImportAndroidHardwareBufferInfoANDROID in{VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, nullptr, buffer};
    const VkMemoryDedicatedAllocateInfo own{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, &in, image, {}};
    const VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &own, properties.allocationSize,
                                    vk.type(properties.memoryTypeBits, 0)};
    check(vk.AllocateMemory(device, &info, nullptr, &memory), "vkAllocateMemory of a gralloc buffer");
    check(vk.BindImageMemory(device, image, memory, 0), "vkBindImageMemory of a gralloc buffer");
  };
  import(shape.format, out.image, out.memory);
  if (shape.format == VK_FORMAT_R8G8B8A8_UNORM) import(VK_FORMAT_R8G8B8A8_SRGB, out.srgb, out.second_memory);
  if (shape.format == VK_FORMAT_R8G8B8A8_SRGB) import(VK_FORMAT_R8G8B8A8_UNORM, out.bytes, out.second_memory);

  const bool srgb = shape.format == VK_FORMAT_R8G8B8A8_SRGB;
  const EGLint attributes[]{EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, srgb ? EGL_GL_COLORSPACE_KHR : EGL_NONE, EGL_GL_COLORSPACE_SRGB_KHR, EGL_NONE};
  const auto image = gl<PFNEGLCREATEIMAGEKHRPROC>("eglCreateImageKHR")(display(), EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID,
                                                                      static_cast<EGLClientBuffer>(window_buffer(buffer)), attributes);
  if (image == EGL_NO_IMAGE_KHR) stop(std::format("eglCreateImageKHR: {:#x}", gl<PFNEGLGETERRORPROC>("eglGetError")()));
  gl_error();
  gl<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>("glEGLImageTargetTexture2DOES")(target, image);
  const auto e = gl_error();
  gl<PFNEGLDESTROYIMAGEKHRPROC>("eglDestroyImageKHR")(display(), image);  // the texture keeps the buffer
  if (e != GL_NO_ERROR) stop(std::format("glEGLImageTargetTexture2DOES: GL error {:#x}", e));
}

// --- memory that Vulkan allocates and OpenGL imports
void from_memory(Storage& out, GLenum target, int format, const Sharing& way) {
  const auto& shape = out.shape;
  const auto device = gpu_device_state().device;
  const bool encoded = shape.format == VK_FORMAT_R8G8B8A8_SRGB, pair = encoded || shape.format == VK_FORMAT_R8G8B8A8_UNORM;
  constexpr auto kind = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
  // What the driver compresses has neither storage use nor another format (docs/steam-gpu.md)
  const VkImageUsageFlags more = way.compressed ? 0 : VK_IMAGE_USAGE_STORAGE_BIT;
  const VkImageCreateFlags flags = way.compressed ? 0 : VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
  const auto needs = [&](VkImage image) {
    const VkImageMemoryRequirementsInfo2 of{VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, nullptr, image};
    VkMemoryRequirements2 need{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    vk.GetImageMemoryRequirements2(device, &of, &need);
    return need.memoryRequirements;
  };
  const VkImageCreateFlags alias = pair && !way.dedicated ? VK_IMAGE_CREATE_ALIAS_BIT : 0;
  out.image = make_image(shape, shape.format, flags | alias, more, kind);
  const auto need = needs(out.image);
  out.about = std::format("{:.1f} MB, to {}", double(need.size) / 1e6, need.alignment);
  const VkMemoryDedicatedAllocateInfo own{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, nullptr, out.image, {}};
  const VkExportMemoryAllocateInfo exported{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, way.dedicated ? &own : nullptr, kind};
  const VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &exported, need.size,
                                  vk.type(need.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
  check(vk.AllocateMemory(device, &info, nullptr, &out.memory), "vkAllocateMemory");
  check(vk.BindImageMemory(device, out.image, out.memory, 0), "vkBindImageMemory");
  const auto descriptor = [&] {
    int fd = -1;
    const VkMemoryGetFdInfoKHR get{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, nullptr, out.memory, kind};
    check(vk.GetMemoryFdKHR(device, &get, &fd), "vkGetMemoryFdKHR");
    return fd;
  };
  auto& second = encoded ? out.bytes : out.srgb;  // the same bytes in the other encoding
  if (pair) {
    second = make_image(shape, encoded ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R8G8B8A8_SRGB, flags | alias, more, kind);
    if (needs(second).size != need.size) {
      vk.DestroyImage(device, second, nullptr);
      second = {};
    } else if (way.dedicated) {
      // one image to a dedicated memory: the same bytes imported once more
      const int fd = descriptor();
      const VkMemoryDedicatedAllocateInfo its{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, nullptr, second, {}};
      const VkImportMemoryFdInfoKHR in{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, &its, kind, fd};
      const VkMemoryAllocateInfo again{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &in, need.size, info.memoryTypeIndex};
      if (const auto r = vk.AllocateMemory(device, &again, nullptr, &out.second_memory); r != VK_SUCCESS) {
        ::close(fd);
        check(r, "vkAllocateMemory of the same memory");
      }
      check(vk.BindImageMemory(device, second, out.second_memory, 0), "vkBindImageMemory");
    } else {
      check(vk.BindImageMemory(device, second, out.memory, 0), "vkBindImageMemory");
    }
  }

  const int fd = descriptor();
  gl_error();
  GLuint object = 0;
  gl<PFNGLCREATEMEMORYOBJECTSEXTPROC>("glCreateMemoryObjectsEXT")(1, &object);
  if (way.dedicated) {
    const GLint yes = GL_TRUE;
    gl<PFNGLMEMORYOBJECTPARAMETERIVEXTPROC>("glMemoryObjectParameterivEXT")(object, GL_DEDICATED_MEMORY_OBJECT_EXT, &yes);
  }
  gl<PFNGLIMPORTMEMORYFDEXTPROC>("glImportMemoryFdEXT")(object, need.size, GL_HANDLE_TYPE_OPAQUE_FD_EXT, fd);  // takes the descriptor
  if (const auto e = gl_error(); e != GL_NO_ERROR) {
    ::close(fd);
    stop(std::format("glImportMemoryFdEXT: GL error {:#x}", e));
  }
  gl<PFNGLTEXPARAMETERIPROC>("glTexParameteri")(target, GL_TEXTURE_TILING_EXT, GL_OPTIMAL_TILING_EXT);
  if (target == GL_TEXTURE_2D_ARRAY)
    gl<PFNGLTEXSTORAGEMEM3DEXTPROC>("glTexStorageMem3DEXT")(target, GLsizei(shape.levels), kGlFormats[format], GLsizei(shape.width),
                                                            GLsizei(shape.height), GLsizei(shape.layers), object, 0);
  else
    gl<PFNGLTEXSTORAGEMEM2DEXTPROC>("glTexStorageMem2DEXT")(target, GLsizei(shape.levels), kGlFormats[format], GLsizei(shape.width),
                                                            GLsizei(shape.height), object, 0);
  const auto e = gl_error();
  gl<PFNGLDELETEMEMORYOBJECTSEXTPROC>("glDeleteMemoryObjectsEXT")(1, &object);  // the texture keeps the memory
  if (e != GL_NO_ERROR) stop(std::format("glTexStorageMem: GL error {:#x}", e));
}
}  // namespace

Storage::~Storage() {
  const auto device = gpu_device_state().device;
  if (!device) return;
  try {
    finish();
  } catch (...) {
  }
  forget(*this);
  for (auto i : {srgb, bytes, image})
    if (i) vk.DestroyImage(device, i, nullptr);
  for (auto m : {second_memory, memory})
    if (m) vk.FreeMemory(device, m, nullptr);
}

void take(VkCommandBuffer c, const Storage& s, VkImage image) {
  const auto family = gpu_device_state().queue_family;
  if (s.buffer) barrier(c, image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, s.shape.levels, s.shape.layers);
  else barrier(c, image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, s.shape.levels, s.shape.layers, VK_QUEUE_FAMILY_EXTERNAL, family);
}
void give(VkCommandBuffer c, const Storage& s, VkImage image) {
  const auto family = gpu_device_state().queue_family;
  if (s.buffer) barrier(c, image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, s.shape.levels, s.shape.layers);
  else barrier(c, image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, s.shape.levels, s.shape.layers, family, VK_QUEUE_FAMILY_EXTERNAL);
}

std::shared_ptr<Storage> allocate_in(int way, GLenum target, const Shape& shape) {
  const int format = format_index(shape.format);
  if (format < 0) stop("a format that the two drivers do not share");
  if (way < 0 || way >= int(std::size(kSharings))) stop("no way to share this format");
  auto out = std::make_shared<Storage>();
  out->shape = shape;
  out->target = target;
  const auto& how = kSharings[way];
  (how.gralloc ? from_gralloc : from_memory)(*out, target, format, how);
  submit([&](VkCommandBuffer c) {
    for (auto image : {out->image, out->srgb, out->bytes})
      if (image) barrier(c, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, shape.levels, shape.layers);
  }, false, true);
  know(*out);
  return out;
}
}  // namespace venture::gfx::native_gles
