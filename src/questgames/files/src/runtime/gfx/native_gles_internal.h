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
  X(ResetCommandBuffer) X(CmdPipelineBarrier) X(CmdBlitImage) X(CmdCopyImage) X(CmdCopyImageToBuffer) X(CmdClearColorImage) X(CreateFence)    \
  X(WaitForFences) X(ResetFences) X(CreateSemaphore) X(ImportSemaphoreFdKHR) X(QueueSubmit)              \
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
// `record`, after what OpenGL drew so far (if after_drawing). wait: until it is done. Its number.
//
// The other order, that OpenGL does not draw over what Vulkan still reads, needs no fence of Vulkan's in OpenGL. It had one until
// 2026-12-24 (vkGetSemaphoreFdKHR, eglWaitSyncKHR): the driver has it a moment after the submission, our layer submits on a thread of its own,
// and to ask until it is there is to touch a semaphore that the other thread is at. Games draw into their pictures in turn: the one shown
// now is drawn over in two frames or more, so it is enough that the copies of the frames before are done, which they are.
std::uint64_t submit(const std::function<void(VkCommandBuffer)>& record, bool after_drawing = true, bool wait = false,
                     std::uint64_t due = 0);  // due: SteamVR's frame whose end must find it done, 0: the next
std::uint64_t frame_now();       // SteamVR's
void settle(std::uint64_t number);  // until that submission is done; 0: none
void settle_due();  // until the copies are done whose pictures the game may draw over after this frame's end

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
  bool made_srgb = false;  // the copy converts

 private:
  explicit Look(const Storage& drawn);
  const Storage& drawn_;
  int number_ = 0, format_ = 0;
  VkExtent2D size_{};
  std::unique_ptr<Buffer> shared_, steamvr_;
};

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

// How a picture is copied into SteamVR's image (native_gles_copy.cpp), the cheapest first: a pass of Vulkan's, vkCmdBlitImage, or OpenGL makes
// the picture, by glBlitFramebuffer or a draw, and vkCmdCopyImage takes its bytes on.
enum CopyWay { kPass, kVulkan, kBlitted, kDrawn, kCopyWays };
struct Target {
  VkImage image{};
  VkFormat format{};
  VkExtent2D size{};
  std::uint32_t levels = 1, layer = 0;
};
extern std::array<int, 16> copying;  // the way for each kind (native_gles_rules.h, copy_kind); -1: none was right
void copy_by(int way, const Storage& from, bool as_srgb, const Target& to, bool turned, std::unique_ptr<Look> look = nullptr);  // throws
// One layer of a texture into another's one, turned, scaled and converted as their shapes say, by OpenGL. Its state is kept.
void redraw(int way, GLuint name, GLenum target, const Shape& shape, std::uint32_t layer, const Storage& to, bool turned);
void forget_context();  // the current one
// native_gles_pass.cpp. encoded: the picture's bytes are sRGB.
struct Job {
  const Storage* from;
  std::uint32_t layer, layers;  // of `from`
  bool encoded, turned;
  Target to;
};
void record_pass(VkCommandBuffer c, const Job* jobs, std::size_t count);
void know(const Storage& s);
void forget(const Storage& s);
GLuint make_program(const char* vertex, const char* fragment);  // throws

// How OpenGL's work comes before Vulkan's: by a fence's descriptor, on the GPU, or glFinish.
struct Ways {
  bool drawn_fd = true;
};
extern Ways ways;

// What the checks found, kept from one start to the next (native_gles_rules.h, Found).
struct Found;
// Everything, with a line for each; or only that pictures arrive in the ways found before. Throws if no way carries a picture.
// first: the way to share to begin with. all: the others too, once one is right.
void check_everything(Found& found, int first, bool all);
void check_shortly();
}  // namespace venture::gfx::native_gles
