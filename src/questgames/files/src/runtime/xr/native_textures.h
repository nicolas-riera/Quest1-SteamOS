// A game's eye textures on the headset's own OpenGL ES driver (gfx/native_gles.h): the part of xr/angle_images.cpp that ANGLE's
// images do there.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <map>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "gfx/native_gles.h"
#include "xr/xr_images.h"

namespace venture::xr {
class NativeTextures {
 public:
  using Key = std::pair<const void*, std::uint32_t>;  // a share group, a name in it
  // Storage that Vulkan sees, for a new name bound to `target`. False: it has none; give it ordinary storage.
  bool create(Key key, GLenum target, const ImageDesc& d);
  void forget(Key key);
  const gfx::native_gles::Storage* shared(Key key) const;  // the game's texture itself, if both drivers have the same picture of it
  // The texture (its own memory, or a copy of it: one of the game's own, a cube) into an image of SteamVR's.
  XrResult copy(Key key, GLenum target, const ImageDesc& d, VkImage image, bool bottom_up);
  // OpenXR's way: when the game releases its texture `key`, Vulkan may read it, later: the texture itself, or a copy, a picture a layer.
  XrResult create_staging(Key key, const ImageDesc& d, std::uint32_t layers, StagedImage& slot);
  bool staged(const StagedImage& slot) const { return staging_.contains(&slot); }
  XrResult stage(std::uint32_t name, GLenum target, const ImageDesc& d, StagedImage& slot);
  void destroy_staging(StagedImage& slot);

 private:
  struct Texture {
    GLuint name = 0;
    std::shared_ptr<gfx::native_gles::Storage> storage;
  };
  static Texture make(GLenum target, const gfx::native_gles::Shape& shape, std::string* error);
  static void copy_layers(std::uint32_t name, GLenum target, const ImageDesc& d, std::uint32_t levels, std::uint32_t layer,
                          std::uint32_t count, GLuint to, GLenum to_target);
  std::map<Key, std::shared_ptr<gfx::native_gles::Storage>> own_;
  std::map<std::pair<Key, VkFormat>, std::vector<Texture>> between_;  // one for all layers, or one a layer
  struct Staged {
    std::shared_ptr<gfx::native_gles::Storage> own;
    std::vector<Texture> copies;
  };
  std::map<const StagedImage*, Staged> staging_;
};
}  // namespace venture::xr
