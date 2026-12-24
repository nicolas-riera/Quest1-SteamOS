// SPDX-License-Identifier: GPL-3.0-or-later
#include "xr/backdrop.h"

#include <cstdint>
#include <string_view>
#include <utility>

#include "common/log.h"
#include "encore/rules.h"
#include "gfx/gpu_device.h"
#include "xr/dev_dump.h"
#include "xr/queue.h"
#include "xr/session.h"

namespace venture::xr::backdrop {
namespace {
constexpr std::uint32_t kSide = 64;
struct Black {
  XrSession session{};
  XrSwapchain chain{};
  XrSpace space{};
  std::uint32_t most_layers = 0;
  bool failed = false;
};
Black black;

template <class T>
T vk(const char* name) {
  return reinterpret_cast<T>(gfx::gpu_device().get_instance_proc_addr(session().binding.instance, name));
}
#define VK(name) vk<PFN_##name>(#name)
bool clear(VkImage image) {
  const auto& gpu = session().binding;
  VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pool_info.queueFamilyIndex = gpu.queueFamilyIndex;
  VkCommandPool pool{};
  if (VK(vkCreateCommandPool)(gpu.device, &pool_info, nullptr, &pool) != VK_SUCCESS) return false;
  VkCommandBufferAllocateInfo one{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
  VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
  VkCommandBuffer c{};
  VkFence fence{};
  const VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
  bool good = VK(vkAllocateCommandBuffers)(gpu.device, &one, &c) == VK_SUCCESS &&
              VK(vkCreateFence)(gpu.device, &fence_info, nullptr, &fence) == VK_SUCCESS && VK(vkBeginCommandBuffer)(c, &begin) == VK_SUCCESS;
  if (good) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    const auto barrier = VK(vkCmdPipelineBarrier);
    barrier(c, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    const VkClearColorValue colour{{0, 0, 0, 1}};
    VK(vkCmdClearColorImage)(c, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &colour, 1, &b.subresourceRange);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    VkSubmitInfo work{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    work.commandBufferCount = 1;
    work.pCommandBuffers = &c;
    good = VK(vkEndCommandBuffer)(c) == VK_SUCCESS && VK(vkQueueSubmit)(session().queue, 1, &work, fence) == VK_SUCCESS &&
           VK(vkWaitForFences)(gpu.device, 1, &fence, VK_TRUE, 2'000'000'000) == VK_SUCCESS;
  }
  if (fence) VK(vkDestroyFence)(gpu.device, fence, nullptr);
  VK(vkDestroyCommandPool)(gpu.device, pool, nullptr);
  return good;
}
bool make(XrSession handle) {
  XrSystemProperties properties{XR_TYPE_SYSTEM_PROPERTIES};
  if (XR_SUCCEEDED(::xrGetSystemProperties(host_xr().instance, host_xr().system, &properties)))
    black.most_layers = properties.graphicsProperties.maxLayerCount;
  const XrReferenceSpaceCreateInfo local{XR_TYPE_REFERENCE_SPACE_CREATE_INFO, nullptr, XR_REFERENCE_SPACE_TYPE_LOCAL, {{0, 0, 0, 1}, {0, 0, 0}}};
  if (XR_FAILED(::xrCreateReferenceSpace(handle, &local, &black.space))) return false;
  XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
  info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
  info.format = VK_FORMAT_R8G8B8A8_SRGB;
  info.sampleCount = info.faceCount = info.arraySize = info.mipCount = 1;
  info.width = info.height = kSide;
  HostQueueLock queue(session().uses_shared_gpu);
  if (!queue || XR_FAILED(create_host_swapchain(handle, info, &black.chain))) return false;
  std::uint32_t count = 0, index = 0;
  if (XR_FAILED(::xrEnumerateSwapchainImages(black.chain, 0, &count, nullptr)) || !count) return false;
  std::vector<XrSwapchainImageVulkanKHR> images(count, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR});
  if (XR_FAILED(::xrEnumerateSwapchainImages(black.chain, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(images.data()))) ||
      XR_FAILED(::xrAcquireSwapchainImage(black.chain, nullptr, &index)) || index >= images.size())
    return false;
  const XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, nullptr, 2'000'000'000};
  const bool good = ::xrWaitSwapchainImage(black.chain, &wait) == XR_SUCCESS && clear(images[index].image);
  return XR_SUCCEEDED(dev_release_swapchain(black.chain, nullptr, images[index].image)) && good;
}
void drop() {
  if (black.chain) dev_destroy_swapchain(black.chain);
  if (black.space) ::xrDestroySpace(black.space);
  black = {};
}
}  // namespace

std::shared_ptr<const Frame> extend(XrSession handle, const XrFrameEndInfo& info, std::shared_ptr<const void> game) {
  bool eyes = false;
  for (std::uint32_t i = 0; i < info.layerCount && !eyes; ++i) eyes = info.layers[i] && info.layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION;
  static const bool steamvr = host_xr().runtime_name.starts_with("SteamVR");
  if (!encore::wants_black_behind(steamvr, info.environmentBlendMode == XR_ENVIRONMENT_BLEND_MODE_OPAQUE, info.layerCount, eyes)) return nullptr;
  if (black.session != handle) {
    drop();
    black.session = handle;
    black.failed = !session().binding.device || !make(handle);
    if (black.failed) log::warn("xr", "No black picture could be made to put behind a game's panels");
    else log::info("xr", "Frames without a picture for the eyes get a black one behind their panels");
  }
  if (black.failed || (black.most_layers && info.layerCount >= black.most_layers)) return nullptr;
  auto frame = std::make_shared<Frame>();
  const XrViewLocateInfo where{XR_TYPE_VIEW_LOCATE_INFO, nullptr, session().view_configuration, info.displayTime, black.space};
  XrViewState state{XR_TYPE_VIEW_STATE};
  XrView views[2]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
  std::uint32_t count = 0;
  constexpr auto known = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
  if (XR_FAILED(::xrLocateViews(handle, &where, &state, 2, &count, views)) || count != 2 || (state.viewStateFlags & known) != known) return nullptr;
  for (int eye = 0; eye < 2; ++eye) {
    frame->views[eye].pose = views[eye].pose;
    frame->views[eye].fov = views[eye].fov;
    frame->views[eye].subImage = {black.chain, {{0, 0}, {std::int32_t(kSide), std::int32_t(kSide)}}, 0};
  }
  frame->projection.space = black.space;
  frame->projection.viewCount = 2;
  frame->projection.views = frame->views;
  frame->game = std::move(game);
  frame->layers.reserve(info.layerCount + 1);
  frame->layers.push_back(reinterpret_cast<const XrCompositionLayerBaseHeader*>(&frame->projection));
  frame->layers.insert(frame->layers.end(), info.layers, info.layers + info.layerCount);
  frame->info = info;
  frame->info.layerCount = std::uint32_t(frame->layers.size());
  frame->info.layers = frame->layers.data();
  return frame;
}
void reset_session(XrSession handle) {
  if (black.session == handle) drop();
}
}  // namespace venture::xr::backdrop
