// What native_gles.cpp and its checks (native_gles_check.cpp) share.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <format>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

#include "gfx/gpu_device_internal.h"
#include "gfx/native_gles.h"

namespace venture::gfx::native_gles {
[[noreturn]] inline void stop(const std::string& why) { throw std::runtime_error(why); }
void step(const std::string& text);  // a line of the report, and of the log
void* bionic(const char* library, const char* name);  // a function of one of Android's libraries, or nullptr
template <class T>
T gl(const char* name) {
  auto f = reinterpret_cast<T>(proc(name));
  if (!f) stop(std::string(name) + " is missing");
  return f;
}
GLenum gl_error();  // the first of those that are waiting, all of them taken
void check_gl(const char* what);
void check(VkResult r, const char* what);

// The Vulkan side, on the device that OpenXR and the engine share.
#define ENCORE_DEVICE_CALLS(X)                                                                                               \
  X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements2) X(AllocateMemory) X(FreeMemory) X(BindImageMemory)            \
  X(GetMemoryFdKHR) X(CreateCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer)                  \
  X(ResetCommandBuffer) X(CmdPipelineBarrier) X(CmdBlitImage) X(CmdCopyImageToBuffer) X(CmdClearColorImage) X(CreateFence)    \
  X(WaitForFences) X(ResetFences) X(CreateSemaphore) X(ImportSemaphoreFdKHR) X(GetSemaphoreFdKHR) X(QueueSubmit)              \
  X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) X(MapMemory)
struct Calls {
#define X(name) PFN_vk##name name = nullptr;
  ENCORE_DEVICE_CALLS(X)
#undef X
  VkPhysicalDeviceMemoryProperties memory{};
  void load();
  std::uint32_t type(std::uint32_t bits, VkMemoryPropertyFlags wanted) const;
};
extern Calls vk;
PFN_vkVoidFunction device_call(const char* name);  // one that only a check needs; nullptr if there is none
void barrier(VkCommandBuffer c, VkImage image, VkImageLayout from, VkImageLayout to, std::uint32_t levels, std::uint32_t layers,
             std::uint32_t from_family = VK_QUEUE_FAMILY_IGNORED, std::uint32_t to_family = VK_QUEUE_FAMILY_IGNORED,
             std::uint32_t first_layer = 0);
// `record` between OpenGL's work before (if after_drawing) and its work after (if gl_waits). wait: until it is done.
void submit(const std::function<void(VkCommandBuffer)>& record, bool after_drawing = true, bool gl_waits = true, bool wait = false);

// Memory that the CPU reads (native_gles_look.cpp).
struct Buffer {
  VkBuffer buffer{};
  VkDeviceMemory memory{};
  std::uint8_t* bytes = nullptr;
  explicit Buffer(VkDeviceSize size);
  Buffer(const Buffer&) = delete;
  ~Buffer();
};
void to_host(VkCommandBuffer c);

// With VENTURE_XR_DUMP_DIR set (try.sh dump), some of the pictures on their way to SteamVR are read at each place they pass, told
// of in the log and written there as files: which place it is that turns a game black.
class Look {
 public:
  // nullptr, but for a few pictures some seconds apart.
  static std::unique_ptr<Look> due(const Storage& drawn);
  void shared(VkCommandBuffer c, VkImage image);                                          // GENERAL
  void steamvr(VkCommandBuffer c, VkImage image, VkExtent2D size, std::uint32_t layer);  // TRANSFER_SRC_OPTIMAL
  // After the submission, in the context that drew: reads OpenGL's texture, and says what there is.
  void tell(bool bottom_up);

 private:
  explicit Look(const Storage& drawn);
  const Storage& drawn_;
  int number_ = 0, format_ = 0;
  VkExtent2D size_{};
  std::unique_ptr<Buffer> shared_, steamvr_;
};

// With the same setting, at each picture handed on: how long the GPU was at the game's OpenGL work since the one before, told every
// few seconds. A game that waits for the GPU and one that waits for its own CPU look alike from outside.
void time_the_gpu();

// How a picture is shared (native_gles_share.cpp), the best first.
struct Sharing {
  const char* name;
  bool gralloc;     // a gralloc buffer that both import; else Vulkan's memory, which OpenGL imports
  bool compressed;  // asked for as such
  bool any_format;  // gralloc: the Vulkan image may have views of other formats (as those of src/vklayer-steamvr)
  bool dedicated;   // memory: said to be this image's alone, to both
};
inline constexpr Sharing kSharings[] = {
    {"a gralloc buffer, compressed", true, true, true, true},
    {"a gralloc buffer, compressed, of one format", true, true, false, true},
    {"Vulkan's memory, compressed, dedicated", false, true, false, true},
    {"Vulkan's memory, compressed", false, true, false, false},
    {"a gralloc buffer, not compressed", true, false, true, true},
    {"Vulkan's memory, not compressed", false, false, true, false},
    {"Vulkan's memory, not compressed, dedicated", false, false, true, true},
};
extern std::array<int, 8> sharing;  // native_gles_rules.h, Found
int format_index(VkFormat format);  // -1: one that is not shared
int way_for(const Shape& shape);    // of `sharing`; -1: none is right
std::shared_ptr<Storage> allocate_in(int way, GLenum target, const Shape& shape);  // throws
void take(VkCommandBuffer c, const Storage& s, VkImage image);  // what OpenGL drew, for Vulkan
void give(VkCommandBuffer c, const Storage& s, VkImage image);  // and back

// How the order between the two is kept, each way: by a fence's descriptor, on the GPU, or by waiting on the CPU.
struct Ways {
  bool drawn_fd = true;  // OpenGL's work before Vulkan's; else glFinish
  bool done_fd = true;   // Vulkan's before OpenGL's next; else the CPU waits for the copy
};
extern Ways ways;
// How long Vulkan's descriptors took to be there, at worst, and how many had to be asked for again (native_gles.cpp, done_descriptor).
struct Waited {
  int again = 0;
  double worst_ms = 0;
};
extern Waited waited;

// What the checks found, kept from one start to the next (native_gles_rules.h, Found).
struct Found;
// Everything, with a line for each; or only that pictures arrive in the ways found before. Throws if no way carries a picture.
// first: the way to share to begin with. all: the others too, once one is right.
void check_everything(Found& found, int first, bool all);
void check_shortly();
}  // namespace venture::gfx::native_gles
