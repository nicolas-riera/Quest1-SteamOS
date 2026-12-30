// What bound_sets.cpp uses of Venture's hle/vulkan/internal.h, for bound_sets_test.cpp: the same declarations, with the driver right below.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace venture::vulkan {
enum class Layer { bound_sets };
template <std::size_t N> struct ProcedureName {
  char value[N];
  constexpr ProcedureName(const char (&name)[N]) { std::copy_n(name, N, value); }
};
template <Layer, ProcedureName> PFN_vkVoidFunction cached_layer_proc() { return nullptr; }
PFN_vkVoidFunction raw_device_proc(VkDevice device, const char* name);
PFN_vkVoidFunction raw_physical_proc(VkPhysicalDevice physical, const char* name);
VkPhysicalDevice device_physical(VkDevice device);
std::vector<std::uint32_t> device_queue_families(VkDevice device);
VkDevice command_device(VkCommandBuffer command);
void add_device_release_hook(void (*hook)(VkDevice));

inline constexpr std::uint32_t max_tracked_sets = 32;
std::uint64_t set_layout_hash(const VkDescriptorSetLayoutCreateInfo& info);
struct SetLayoutShape {
  std::uint64_t hash = 0;
  bool used = false;
  bool push = false;
};
struct PipelineLayoutShape {
  std::array<std::uint64_t, max_tracked_sets> prefix{};
  std::uint32_t required = 0;
  std::uint32_t push = 0;
  std::uint32_t count = 0;
};
PipelineLayoutShape pipeline_layout_shape(std::span<const SetLayoutShape> sets, std::span<const VkPushConstantRange> ranges);
struct BindPointSets {
  static constexpr std::uint64_t unknown = ~std::uint64_t(0);
  std::uint32_t bound = 0;
  std::array<std::uint64_t, max_tracked_sets> compat{};
  void bind(const PipelineLayoutShape* layout, std::uint32_t first, std::uint32_t count);
  struct Unmet {
    std::uint32_t missing = 0;
    std::uint32_t incompatible = 0;
  };
  Unmet unmet(const PipelineLayoutShape& pipeline) const;
};
PFN_vkVoidFunction bound_sets_proc(std::string_view name);
void note_venture_compute_pass(VkCommandBuffer command);
std::vector<std::string> bound_sets_fault_notes();
}  // namespace venture::vulkan
