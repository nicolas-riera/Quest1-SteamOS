// The headset's own OpenGL ES driver under a game, instead of ANGLE (docs/quest-games.md, "The game's own driver").
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The first Quest games were made for one driver, Qualcomm's for the Adreno 540, and this headset still has it. Its libEGL and
// libGLESv2 are Android's; libhybris loads them, as it loads the Vulkan driver. A game's calls go to it as they are: its
// extensions, its shader compiler, its program binaries.
//
// What ANGLE gave besides is made here: the pictures that OpenGL draws have to reach SteamVR, which takes Vulkan images. An
// eye texture's memory is allocated by Vulkan, exported, and given to OpenGL (GL_EXT_memory_object_fd: one vendor's two drivers,
// one layout), so that no copy is needed between them. The order of their work is a fence's file descriptor
// (EGL_ANDROID_native_fence_sync, VK_KHR_external_semaphore_fd), or that a picture's copy is done before it is drawn over.
//
// start() tries all of that once, on a small picture, and looks at what arrived. If anything is not as it should be, the
// game runs on ANGLE, as before.
#pragma once

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "gfx/angle.h"

namespace venture::gfx::native_gles {
// Before any other EGL or GL entry point is looked up: loads the driver, makes the Vulkan device, checks the exchange.
// False: ANGLE. ENCORE_GLES=angle asks for that, ENCORE_GLES=native skips the memory of failed starts (native_gles_rules.h).
bool start();
// The same with every check and a line for each (`encore-engine --gles-check`), whatever was found before. Instead of start().
bool start_and_check_all();
bool active();
EGLDisplay display();
// nullptr for what this driver does not have, and for ANGLE's own functions.
void* proc(const char* name);
// What it found, a line a step.
std::string report();

struct Shape {
  std::uint32_t width = 0, height = 0, layers = 1, levels = 1;
  VkFormat format = VK_FORMAT_UNDEFINED;
};
// Whether this driver resolves both views of a multiview pass, if start() has found that out (gfx/multiview_resolve.cpp asks).
std::optional<bool> resolves_every_view();
// Whether a game may draw into such storage itself, with multiview and samples; else its texture is OpenGL's own and copied into one.
bool drawn_into(std::uint32_t layers);
// Whether a game's foveation is done (foveate).
bool foveates();
// The memory of a GL texture, seen as a Vulkan image too.
struct Storage {
  Shape shape;
  GLuint texture = 0;  // the name it was first given to, and that one's target
  GLenum target = 0;
  VkImage image{};
  VkImage srgb{};   // the same bytes read as sRGB, for a UNORM texture that holds encoded colours; may be missing
  VkImage bytes{};  // the same bytes read as they are, for an sRGB one; may be missing
  VkDeviceMemory memory{}, second_memory{};
  mutable VkImageView view{};         // for native_gles_pass.cpp
  mutable VkDescriptorSet picture{};
  std::shared_ptr<void> buffer;  // the gralloc buffer, if it is one
  std::string about;             // for the check's lines
  mutable std::uint64_t copy = 0, copied_in = 0;  // the submission that read it last, and SteamVR's frame then
  mutable std::uint64_t apart = 0;                // the fewest frames there ever were from one use to the next, 0: used once
  ~Storage();
};
// Gives `texture`, a new name bound to `target` (2D, or 2D array for more than a layer), its storage. nullptr: it has none yet.
std::shared_ptr<Storage> allocate(GLuint texture, GLenum target, const Shape& shape, std::string* error);
// Whether pictures of this format and number of layers can be shared. A layered one that cannot goes layer by layer.
bool shares(const Shape& shape);
// What the current context drew so far, then a copy of `from` into `to`, an image of `format` (levels from 0, scaled if the size differs), which
// ends in COLOR_ATTACHMENT_OPTIMAL. The game may draw into `from` again in its turn; if that is each frame, this waits.
bool copy(const Storage& from, bool as_srgb, VkImage to, VkFormat format, VkExtent2D size, std::uint32_t levels, bool bottom_up,
          std::string* error, std::uint32_t to_layer = 0);
// What is submitted to the shared Vulkan queue from here on waits for what the current context drew.
// `drawn`: a picture that is among it.
bool hand_over(std::string* error, const Storage* drawn = nullptr);
// Between these two, the copies made by a pass (native_gles_pass.cpp) are gathered, and go to the GPU together at the end: one fence of
// OpenGL's and one submission for both eyes.
void begin_batch();
bool end_batch(std::string* error);
// For OpenXR's pictures, which the engine's own Vulkan code copies on (xr/guest_images.cpp): the same pass, into its command buffer.
// `layers`: the source of each, `image` of a Storage. The target ends in COLOR_ATTACHMENT_OPTIMAL.
bool record_copy(VkCommandBuffer c, const VkImage* layers, std::uint32_t first, std::uint32_t count, VkImage to, VkFormat format, VkExtent2D size,
                 bool turned, std::string* error);
// SteamVR's images are about to go.
void forget_images(const VkImage* images, std::size_t count);
// A context is no more: neither are the textures and programs made in it, and another may get its number.
void forget_context(EGLContext context);
// Every copy so far is done.
void finish();

// Fixed foveation, as the headset's own runtime sets it on a game's eye textures (native_gles_rules.h). The angles are
// the eyes' fields of view, in radians: left, right, up, down. `eye`: whose picture a texture of one layer holds.
using Fov = std::array<float, 4>;
void foveate(GLuint texture, std::uint32_t layers, int eye, int level, const std::array<Fov, 2>& eyes);
GLenum foveate_now(GLuint texture, std::uint32_t layers, int eye, int level, const std::array<Fov, 2>& eyes);
void forget(GLuint texture);
}  // namespace venture::gfx::native_gles
