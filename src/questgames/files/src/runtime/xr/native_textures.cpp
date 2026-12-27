// SPDX-License-Identifier: GPL-3.0-or-later
#include "xr/native_textures.h"

#include <algorithm>
#include <string>
#include <vector>

#include "common/log.h"

namespace venture::xr {
namespace native = gfx::native_gles;
namespace {
template <class T>
T gl(const char* name) {
  return reinterpret_cast<T>(native::proc(name));
}
XrResult failed(const std::string& what) {
  log::warn("xr-gles", "{}", what);
  return XR_ERROR_RUNTIME_FAILURE;
}
native::Shape shape(const ImageDesc& d, std::uint32_t layers, std::uint32_t levels, VkFormat format) {
  return {d.width, d.height, layers, levels, format};
}
}  // namespace

bool NativeTextures::create(Key key, GLenum target, const ImageDesc& d) {
  if (d.face_count != 1 || d.samples != 1 || !native::drawn_into(d.layers)) return false;
  std::string error;
  auto storage = native::allocate(key.second, target, shape(d, d.layers, d.mip_count, d.vk_format), &error);
  if (!storage) {
    log::warn("xr-gles", "A texture of the game's stays OpenGL's own, and is copied: {}", error);
    return false;
  }
  own_[key] = std::move(storage);
  return true;
}
const native::Storage* NativeTextures::shared(Key key) const {
  const auto it = own_.find(key);
  return it != own_.end() && it->second->buffer ? it->second.get() : nullptr;  // (other memory goes from one driver to the other: take, give)
}
void NativeTextures::forget(Key key) {
  native::forget(key.second);
  own_.erase(key);
  for (auto it = between_.begin(); it != between_.end();) {
    if (it->first.first != key) {
      ++it;
      continue;
    }
    for (auto& t : it->second) gl<PFNGLDELETETEXTURESPROC>("glDeleteTextures")(1, &t.name);
    it = between_.erase(it);
  }
}
NativeTextures::Texture NativeTextures::make(GLenum target, const native::Shape& s, std::string* error) {
  Texture out;
  GLint before = 0;
  gl<PFNGLGETINTEGERVPROC>("glGetIntegerv")(target == GL_TEXTURE_2D ? GL_TEXTURE_BINDING_2D : GL_TEXTURE_BINDING_2D_ARRAY,
                                            &before);
  gl<PFNGLGENTEXTURESPROC>("glGenTextures")(1, &out.name);
  gl<PFNGLBINDTEXTUREPROC>("glBindTexture")(target, out.name);
  out.storage = native::allocate(out.name, target, s, error);
  gl<PFNGLBINDTEXTUREPROC>("glBindTexture")(target, GLuint(before));
  if (!out.storage) {
    gl<PFNGLDELETETEXTURESPROC>("glDeleteTextures")(1, &out.name);
    out.name = 0;
  }
  return out;
}
void NativeTextures::copy_layers(std::uint32_t name, GLenum target, const ImageDesc& d, std::uint32_t levels, std::uint32_t layer,
                                 std::uint32_t count, GLuint to, GLenum to_target) {
  static const auto copy = [] {
    auto f = gl<PFNGLCOPYIMAGESUBDATAPROC>("glCopyImageSubData");
    return f ? f : gl<PFNGLCOPYIMAGESUBDATAPROC>("glCopyImageSubDataEXT");
  }();
  if (!copy) return;
  // (a cube's faces are its layers, +X to -Z)
  for (std::uint32_t level = 0; level < levels; ++level)
    for (std::uint32_t i = 0; i < count; ++i)
      copy(name, target, GLint(level), 0, 0, GLint(layer + i), to, to_target, GLint(level), 0, 0, GLint(i),
           GLsizei(std::max(1u, d.width >> level)), GLsizei(std::max(1u, d.height >> level)), 1);
}

XrResult NativeTextures::copy(Key key, GLenum target, const ImageDesc& d, VkImage image, bool bottom_up) {
  const std::uint32_t levels = d.host_mip_count ? d.host_mip_count : d.mip_count, layers = d.layers * d.face_count;
  const auto format = d.copy_format();
  const bool encoded = format != d.vk_format;
  const auto host = d.host_format == VK_FORMAT_UNDEFINED ? format : d.host_format;  // SteamVR has no RGBA8 that is not sRGB
  const VkExtent2D size = d.scaled() ? VkExtent2D{d.host_width, d.host_height} : VkExtent2D{d.width, d.height};
  std::string error;
  if (auto it = own_.find(key); it != own_.end() && (!encoded || it->second->srgb))
    return native::copy(*it->second, encoded, image, host, size, levels, bottom_up, &error)
               ? XR_SUCCESS
               : failed("Handing a picture to SteamVR: " + error);
  auto& between = between_[{key, format}];
  const bool together = layers > 1 && native::shares(shape(d, layers, levels, format));
  const std::uint32_t each = together ? layers : 1;
  const auto to_target = each > 1 ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
  while (between.size() * each < layers) {
    auto t = make(to_target, shape(d, each, levels, format), &error);
    if (!t.storage) return failed("No texture between OpenGL's and SteamVR's: " + error);
    between.push_back(std::move(t));
  }
  for (std::uint32_t i = 0; i < between.size(); ++i)
    copy_layers(key.second, target, d, levels, i * each, each, between[i].name, to_target);
  for (std::uint32_t i = 0; i < between.size(); ++i)
    if (!native::copy(*between[i].storage, false, image, host, size, levels, bottom_up, &error, i * each))
      return failed("Handing a picture to SteamVR: " + error);
  return XR_SUCCESS;
}

XrResult NativeTextures::create_staging(Key key, const ImageDesc& d, std::uint32_t layers, StagedImage& slot) {
  auto& staged = staging_[&slot];
  if (auto it = own_.find(key); it != own_.end()) {
    // the game's texture is shared memory already: Vulkan reads that
    staged.own = it->second;
    slot.layers.assign(layers, it->second->image);
  } else
    for (std::uint32_t i = 0; i < layers; ++i) {
      std::string error;
      auto t = make(GL_TEXTURE_2D, shape(d, 1, 1, d.vk_format), &error);
      if (!t.storage) {
        destroy_staging(slot);
        failed("No picture for SteamVR's side: " + error);
        return XR_ERROR_FEATURE_UNSUPPORTED;
      }
      slot.layers.push_back(t.storage->image);
      staged.copies.push_back(std::move(t));
    }
  slot.layouts.assign(layers, VK_IMAGE_LAYOUT_GENERAL);
  slot.idle_layout = VK_IMAGE_LAYOUT_GENERAL;
  slot.staged = false;
  return XR_SUCCESS;
}
XrResult NativeTextures::stage(std::uint32_t name, GLenum target, const ImageDesc& d, StagedImage& slot) {
  auto it = staging_.find(&slot);
  if (it == staging_.end()) return XR_ERROR_GRAPHICS_DEVICE_INVALID;
  const auto& [own, copies] = it->second;
  for (std::uint32_t i = 0; i < copies.size(); ++i) copy_layers(name, target, d, 1, i, 1, copies[i].name, GL_TEXTURE_2D);
  std::string error;
  if (!native::hand_over(&error, own ? own.get() : copies.empty() ? nullptr : copies[0].storage.get()))
    return failed("Handing a picture to Vulkan: " + error);
  slot.layouts.assign(slot.layers.size(), VK_IMAGE_LAYOUT_GENERAL);
  slot.staged = true;
  return XR_SUCCESS;
}
void NativeTextures::destroy_staging(StagedImage& slot) {
  auto it = staging_.find(&slot);
  if (it == staging_.end()) return;
  for (auto& t : it->second.copies) gl<PFNGLDELETETEXTURESPROC>("glDeleteTextures")(1, &t.name);
  staging_.erase(it);
  slot = {};
}
}  // namespace venture::xr
