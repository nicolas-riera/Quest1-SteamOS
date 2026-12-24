#pragma once
#include <vulkan/vulkan.h>
#include <mutex>
#include <string>
namespace venture::gfx {
struct GpuDevice {
  VkInstance instance{};
  VkPhysicalDevice physical_device{};
  VkDevice device{};
  VkQueue queue{};
  std::uint32_t queue_family = 0;
  PFN_vkGetInstanceProcAddr get_instance_proc_addr{};
  std::recursive_mutex queue_lock;
};
GpuDevice& gpu_device_state();
bool create_device_for_native_gles(std::string* error);
void abandon_native_gles_device();
}  // namespace venture::gfx
