// Descriptor sets that hold something harmless, for a set index that a game never binds and its shaders read (hle/vulkan/bound_sets.cpp, #294).
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Venture binds null descriptors there. This GPU's driver has none (VK_EXT_robustness2's nullDescriptor), so the sets hold real things, the
// smallest there are: a picture of one texel, all zero, of the kind that the shader takes it for (encore/shader_reads.h); a buffer
// of zeros; a sampler. Zeros because that is what a null descriptor reads, and because a loop that counts up to a zero ends.
// What a shader may write (storage buffers, storage images) is apart from what only is read, or the zeros would not stay zeros.
//
// Each thing is made the first time that it is needed, once a device, and lives as long as the device. A game that binds all it reads
// makes none of them.
#pragma once
#include "encore/shader_reads.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <tuple>
#include <vector>
#include <vulkan/vulkan.h>

namespace encore {
struct SetBinding {
  std::uint32_t binding = 0;
  VkDescriptorType type{};
  std::uint32_t count = 0;
  bool immutable = false;   // its samplers are the layout's
  bool converts = false;    // one of them converts from YCbCr: only a picture made with the same conversion goes with it
  bool variable = false;    // the allocation says how many
};

inline const char* type_name(VkDescriptorType type) {
  switch (type) {
    case VK_DESCRIPTOR_TYPE_SAMPLER: return "sampler";
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER: return "image with sampler";
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE: return "sampled image";
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE: return "storage image";
    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER: return "uniform texel buffer";
    case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER: return "storage texel buffer";
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER: return "uniform buffer";
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER: return "storage buffer";
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC: return "uniform buffer with an offset";
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC: return "storage buffer with an offset";
    case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT: return "input attachment";
    default: return "descriptor of another type";
  }
}
inline const Read* find_read(std::span<const Read> reads, std::uint32_t binding) {
  for (const auto& r : reads)
    if (r.binding == binding) return &r;
  return nullptr;
}
// "0 uniform buffer, 1 image with sampler (2D, layers) x4": what the shaders read of a set; without `reads`, all that it has
inline std::string describe(std::span<const SetBinding> bindings, const std::vector<Read>* reads) {
  std::string text;
  for (const auto& b : bindings) {
    const auto* r = reads ? find_read(*reads, b.binding) : nullptr;
    if (reads && !r) continue;
    text += std::format("{}{} {}", text.empty() ? "" : ", ", b.binding, type_name(b.type));
    if (r && r->dim != Read::Dim::none) {
      constexpr const char* dims[] = {"1D", "2D", "3D", "cube", "rectangle", "buffer", "subpass"};
      constexpr const char* numbers[] = {"", ", signed", ", unsigned"};
      text += std::format(" ({}{}{}{}{})", dims[int(r->dim)], r->layered ? ", layers" : "", r->multisampled ? ", samples" : "",
                          r->depth ? ", depth" : "", numbers[int(r->number)]);
    }
    if (b.count != 1) text += std::format(" x{}", b.count);
  }
  return text;
}

class StandIns {
 public:
  struct Host {
    VkPhysicalDevice physical{};
    VkDevice device{};
    std::uint32_t family = 0;  // a queue that the device was made with
    VkQueue queue{};
    std::recursive_mutex* queue_mutex = nullptr;
    std::function<PFN_vkVoidFunction(const char*)> proc, physical_proc;
  };
  static constexpr std::uint32_t most = 256;  // descriptors of one binding: what is above is an array for descriptor indexing

  explicit StandIns(Host host) : host_(std::move(host)) {
    physical<PFN_vkGetPhysicalDeviceProperties>("vkGetPhysicalDeviceProperties")(host_.physical, &properties_);
    physical<PFN_vkGetPhysicalDeviceMemoryProperties>("vkGetPhysicalDeviceMemoryProperties")(host_.physical, &memory_);
  }
  StandIns(const StandIns&) = delete;
  StandIns& operator=(const StandIns&) = delete;
  // The device is idle: the game destroys it
  ~StandIns() {
    for (auto pool : pools_) vk<PFN_vkDestroyDescriptorPool>("vkDestroyDescriptorPool")(host_.device, pool, nullptr);
    for (auto pool : command_pools_) vk<PFN_vkDestroyCommandPool>("vkDestroyCommandPool")(host_.device, pool, nullptr);
    for (auto fence : fences_) vk<PFN_vkDestroyFence>("vkDestroyFence")(host_.device, fence, nullptr);
    for (auto s : samplers_)
      if (s) vk<PFN_vkDestroySampler>("vkDestroySampler")(host_.device, s, nullptr);
    for (const auto& [key, view] : views_) vk<PFN_vkDestroyImageView>("vkDestroyImageView")(host_.device, view, nullptr);
    for (const auto& [key, view] : texels_) vk<PFN_vkDestroyBufferView>("vkDestroyBufferView")(host_.device, view, nullptr);
    for (const auto& [key, image] : images_) vk<PFN_vkDestroyImage>("vkDestroyImage")(host_.device, image, nullptr);
    for (auto b : buffers_)
      if (b) vk<PFN_vkDestroyBuffer>("vkDestroyBuffer")(host_.device, b, nullptr);
    for (auto m : memories_) vk<PFN_vkFreeMemory>("vkFreeMemory")(host_.device, m, nullptr);
  }

  // Writes for a set of this shape; they point into this object and `infos`. `reads`: what the shaders take the bindings for, and
  // only these are written; nullptr: not known, all are, pictures as flat ones of floats. False, and why, if one cannot be had.
  struct Infos {
    std::vector<std::vector<VkDescriptorImageInfo>> images;
    std::vector<std::vector<VkDescriptorBufferInfo>> buffers;
    std::vector<std::vector<VkBufferView>> texels;
    std::vector<VkWriteDescriptorSet> writes;
  };
  bool writes(std::span<const SetBinding> bindings, const std::vector<Read>* reads, VkDescriptorSet target, Infos& infos, std::string& why) {
    infos = {};
    for (const auto& b : bindings) {
      const auto* found = reads ? find_read(*reads, b.binding) : nullptr;
      if (!b.count || (reads && !found)) continue;
      const Read read = found ? *found : Read{0, b.binding, Read::Dim::d2};
      if (b.count > most) return refuse(why, b, "an array too long");
      VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
      w.dstSet = target;
      w.dstBinding = b.binding;
      w.descriptorCount = b.count;
      w.descriptorType = b.type;
      switch (b.type) {
        case VK_DESCRIPTOR_TYPE_SAMPLER:
          if (b.immutable) continue;
          [[fallthrough]];
        case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
        case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
        case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT: {
          if (b.converts) return refuse(why, b, "its sampler converts from YCbCr");
          const bool stored = b.type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
          VkDescriptorImageInfo info{VK_NULL_HANDLE, VK_NULL_HANDLE, stored ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
          if (b.type == VK_DESCRIPTOR_TYPE_SAMPLER || (b.type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && !b.immutable))
            if (!(info.sampler = sampler(read.depth))) return refuse(why, b, "no sampler");
          if (b.type != VK_DESCRIPTOR_TYPE_SAMPLER)
            if (!(info.imageView = view(read, stored))) return refuse(why, b, "no picture of its kind");
          w.pImageInfo = infos.images.emplace_back(b.count, info).data();
          break;
        }
        case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
        case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER: {
          const auto v = texels(read, b.type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER);
          if (!v) return refuse(why, b, "no buffer of its format");
          w.pTexelBufferView = infos.texels.emplace_back(b.count, v).data();
          break;
        }
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC: {
          const bool stored = b.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER || b.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
          const VkDescriptorBufferInfo info{buffer(stored), 0, size(stored)};
          if (!info.buffer) return refuse(why, b, "no buffer");
          w.pBufferInfo = infos.buffers.emplace_back(b.count, info).data();
          break;
        }
        default: return refuse(why, b, "no stand-in for it");
      }
      infos.writes.push_back(w);
    }
    return true;
  }

  // A set made with `layout`, from a pool of its own. VK_NULL_HANDLE, and why, if it cannot be had.
  VkDescriptorSet set(VkDescriptorSetLayout layout, VkDescriptorPoolCreateFlags flags, std::span<const SetBinding> bindings,
                      const std::vector<Read>* reads, std::string& why) {
    std::map<VkDescriptorType, std::uint32_t> sizes;
    std::uint32_t variable = 0;
    bool varies = false;
    for (const auto& b : bindings) {
      if (!b.count) continue;
      const auto count = b.variable ? std::min(b.count, most) : b.count;
      if (b.variable) variable = count, varies = true;
      sizes[b.type] += count;
    }
    std::vector<VkDescriptorPoolSize> list;
    for (const auto& [type, count] : sizes) list.push_back({type, count});
    if (list.empty()) return why = "it has no bindings", VK_NULL_HANDLE;
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.flags = flags;
    pi.maxSets = 1;
    pi.poolSizeCount = std::uint32_t(list.size());
    pi.pPoolSizes = list.data();
    VkDescriptorPool pool{};
    if (vk<PFN_vkCreateDescriptorPool>("vkCreateDescriptorPool")(host_.device, &pi, nullptr, &pool) != VK_SUCCESS)
      return why = "no descriptor pool for it", VK_NULL_HANDLE;
    pools_.push_back(pool);
    VkDescriptorSetVariableDescriptorCountAllocateInfo counts{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO};
    counts.descriptorSetCount = 1;
    counts.pDescriptorCounts = &variable;
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, varies ? &counts : nullptr, pool, 1, &layout};
    VkDescriptorSet result{};
    if (vk<PFN_vkAllocateDescriptorSets>("vkAllocateDescriptorSets")(host_.device, &ai, &result) != VK_SUCCESS)
      return why = "no descriptor set for it", VK_NULL_HANDLE;
    std::vector<SetBinding> held(bindings.begin(), bindings.end());
    for (auto& b : held)
      if (b.variable) b.count = std::min(b.count, most);
    Infos infos;
    if (!writes(held, reads, result, infos, why)) return VK_NULL_HANDLE;
    if (!infos.writes.empty())
      vk<PFN_vkUpdateDescriptorSets>("vkUpdateDescriptorSets")(host_.device, std::uint32_t(infos.writes.size()), infos.writes.data(), 0, nullptr);
    return result;
  }

 private:
  static constexpr VkDeviceSize uniform_bytes = 65536, stored_bytes = 65536;
  // image type, format, samples, stored
  using ImageKey = std::tuple<int, int, int, bool>;

  template <class F> F vk(const char* name) const { return reinterpret_cast<F>(host_.proc(name)); }
  template <class F> F physical(const char* name) const { return reinterpret_cast<F>(host_.physical_proc(name)); }
  static bool refuse(std::string& why, const SetBinding& b, const char* what) {
    why = std::format("binding {}, {}: {}", b.binding, type_name(b.type), what);
    return false;
  }
  VkDeviceSize size(bool stored) const {
    return stored ? std::min<VkDeviceSize>(stored_bytes, properties_.limits.maxStorageBufferRange)
                  : std::min<VkDeviceSize>(uniform_bytes, properties_.limits.maxUniformBufferRange);
  }

  static VkFormat storage_format(std::uint8_t spirv, Read::Number number) {
    constexpr VkFormat formats[] = {
        VK_FORMAT_UNDEFINED, VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32_SFLOAT, VK_FORMAT_R8G8B8A8_UNORM,
        VK_FORMAT_R8G8B8A8_SNORM, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_B10G11R11_UFLOAT_PACK32, VK_FORMAT_R16_SFLOAT,
        VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_FORMAT_R16G16_UNORM, VK_FORMAT_R8G8_UNORM, VK_FORMAT_R16_UNORM,
        VK_FORMAT_R8_UNORM, VK_FORMAT_R16G16B16A16_SNORM, VK_FORMAT_R16G16_SNORM, VK_FORMAT_R8G8_SNORM, VK_FORMAT_R16_SNORM, VK_FORMAT_R8_SNORM,
        VK_FORMAT_R32G32B32A32_SINT, VK_FORMAT_R16G16B16A16_SINT, VK_FORMAT_R8G8B8A8_SINT, VK_FORMAT_R32_SINT, VK_FORMAT_R32G32_SINT,
        VK_FORMAT_R16G16_SINT, VK_FORMAT_R8G8_SINT, VK_FORMAT_R16_SINT, VK_FORMAT_R8_SINT, VK_FORMAT_R32G32B32A32_UINT,
        VK_FORMAT_R16G16B16A16_UINT, VK_FORMAT_R8G8B8A8_UINT, VK_FORMAT_R32_UINT, VK_FORMAT_A2B10G10R10_UINT_PACK32, VK_FORMAT_R32G32_UINT,
        VK_FORMAT_R16G16_UINT, VK_FORMAT_R8G8_UINT, VK_FORMAT_R16_UINT, VK_FORMAT_R8_UINT};
    if (spirv && spirv < std::size(formats)) return formats[spirv];
    return number == Read::Number::real ? VK_FORMAT_R8G8B8A8_UNORM : number == Read::Number::sint ? VK_FORMAT_R32_SINT : VK_FORMAT_R32_UINT;
  }

  std::uint32_t memory_type(std::uint32_t allowed, VkMemoryPropertyFlags wanted) const {
    for (const auto flags : {wanted, VkMemoryPropertyFlags(0)})
      for (std::uint32_t i = 0; i < memory_.memoryTypeCount; ++i)
        if ((allowed >> i & 1) && (memory_.memoryTypes[i].propertyFlags & flags) == flags &&
            !(memory_.memoryTypes[i].propertyFlags & (VK_MEMORY_PROPERTY_PROTECTED_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT)) &&
            (flags || !(wanted & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)))
          return i;
    return memory_.memoryTypeCount;
  }
  VkDeviceMemory allocate(const VkMemoryRequirements& needs, VkMemoryPropertyFlags wanted) {
    const auto type = memory_type(needs.memoryTypeBits, wanted);
    if (type == memory_.memoryTypeCount) return VK_NULL_HANDLE;
    const VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, needs.size, type};
    VkDeviceMemory memory{};
    if (vk<PFN_vkAllocateMemory>("vkAllocateMemory")(host_.device, &info, nullptr, &memory) != VK_SUCCESS) return VK_NULL_HANDLE;
    memories_.push_back(memory);
    return memory;
  }

  VkBuffer buffer(bool stored) {
    auto& made = buffers_[stored];
    if (made) return made;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size(stored);
    info.usage = stored ? VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT
                        : VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT;
    VkBuffer b{};
    if (vk<PFN_vkCreateBuffer>("vkCreateBuffer")(host_.device, &info, nullptr, &b) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkMemoryRequirements needs{};
    vk<PFN_vkGetBufferMemoryRequirements>("vkGetBufferMemoryRequirements")(host_.device, b, &needs);
    const auto memory = allocate(needs, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    void* at = nullptr;
    if (!memory || vk<PFN_vkMapMemory>("vkMapMemory")(host_.device, memory, 0, VK_WHOLE_SIZE, 0, &at) != VK_SUCCESS ||
        vk<PFN_vkBindBufferMemory>("vkBindBufferMemory")(host_.device, b, memory, 0) != VK_SUCCESS) {
      vk<PFN_vkDestroyBuffer>("vkDestroyBuffer")(host_.device, b, nullptr);
      return VK_NULL_HANDLE;
    }
    std::memset(at, 0, std::size_t(needs.size));
    vk<PFN_vkUnmapMemory>("vkUnmapMemory")(host_.device, memory);
    return made = b;
  }
  VkBufferView texels(const Read& read, bool stored) {
    const auto format = stored ? storage_format(read.format, read.number)
                        : read.number == Read::Number::real ? VK_FORMAT_R32G32B32A32_SFLOAT
                        : read.number == Read::Number::sint ? VK_FORMAT_R32_SINT : VK_FORMAT_R32_UINT;
    auto& made = texels_[{int(format), stored}];
    if (made) return made;
    VkFormatProperties can{};
    physical<PFN_vkGetPhysicalDeviceFormatProperties>("vkGetPhysicalDeviceFormatProperties")(host_.physical, format, &can);
    if (!(can.bufferFeatures & (stored ? VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT : VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT)))
      return VK_NULL_HANDLE;
    VkBufferViewCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO};
    if (!(info.buffer = buffer(stored))) return VK_NULL_HANDLE;
    info.format = format;
    info.range = 4096;  // 256 texels of the largest format: less than any limit
    if (vk<PFN_vkCreateBufferView>("vkCreateBufferView")(host_.device, &info, nullptr, &made) != VK_SUCCESS) made = VK_NULL_HANDLE;
    return made;
  }
  VkSampler sampler(bool compares) {
    auto& made = samplers_[compares];
    if (made) return made;
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = info.minFilter = VK_FILTER_NEAREST;  // the only one that every format has
    info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.compareEnable = compares;
    info.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    if (vk<PFN_vkCreateSampler>("vkCreateSampler")(host_.device, &info, nullptr, &made) != VK_SUCCESS) made = VK_NULL_HANDLE;
    return made;
  }

  VkImageView view(const Read& read, bool stored) {
    VkImageViewType type = VK_IMAGE_VIEW_TYPE_2D;
    int dims = 2;
    switch (read.dim) {
      case Read::Dim::d1: dims = 1, type = read.layered ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D; break;
      case Read::Dim::d3: dims = 3, type = VK_IMAGE_VIEW_TYPE_3D; break;
      case Read::Dim::cube: type = read.layered ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE; break;
      default: type = read.layered ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D; break;
    }
    const auto format = stored                                    ? storage_format(read.format, read.number)
                        : read.depth && dims == 2                  ? VK_FORMAT_D16_UNORM
                        : read.number == Read::Number::real         ? VK_FORMAT_R8G8B8A8_UNORM
                        : read.number == Read::Number::sint         ? VK_FORMAT_R8G8B8A8_SINT
                                                                    : VK_FORMAT_R8G8B8A8_UINT;
    const ImageKey key{dims, int(format), read.multisampled ? 4 : 1, stored};
    auto& made = views_[{key, int(type)}];
    if (made) return made;
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    if (!(info.image = image(key))) return VK_NULL_HANDLE;
    info.viewType = type;
    info.format = format;
    const bool six = type == VK_IMAGE_VIEW_TYPE_CUBE || type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY || type == VK_IMAGE_VIEW_TYPE_2D_ARRAY ||
                     type == VK_IMAGE_VIEW_TYPE_1D_ARRAY;
    info.subresourceRange = {aspect(format), 0, 1, 0, six ? 6u : 1u};
    if (vk<PFN_vkCreateImageView>("vkCreateImageView")(host_.device, &info, nullptr, &made) != VK_SUCCESS) made = VK_NULL_HANDLE;
    return made;
  }
  static VkImageAspectFlags aspect(VkFormat format) {
    return format == VK_FORMAT_D16_UNORM ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  }
  // One texel, zero, six layers (but a 3D one): the same picture is flat, layered and a cube
  VkImage image(const ImageKey& key) {
    if (const auto it = images_.find(key); it != images_.end()) return it->second;
    const auto [dims, number, samples, stored] = key;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.flags = dims == 2 && samples == 1 ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
    info.imageType = dims == 1 ? VK_IMAGE_TYPE_1D : dims == 3 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.format = VkFormat(number);
    info.extent = {1, 1, 1};
    info.mipLevels = 1;
    info.arrayLayers = dims == 3 ? 1 : 6;
    info.samples = VkSampleCountFlagBits(samples);
    info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | (stored ? VK_IMAGE_USAGE_STORAGE_BIT : VK_IMAGE_USAGE_SAMPLED_BIT);
    if (!stored && dims == 2) info.usage |= VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    VkImageFormatProperties can{};
    const auto ask = physical<PFN_vkGetPhysicalDeviceImageFormatProperties>("vkGetPhysicalDeviceImageFormatProperties");
    auto fits = [&] {
      return ask(host_.physical, info.format, info.imageType, info.tiling, info.usage, info.flags, &can) == VK_SUCCESS &&
             (can.sampleCounts & info.samples) && can.maxArrayLayers >= info.arrayLayers;
    };
    if (!fits()) {
      info.usage &= ~VkImageUsageFlags(VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT);
      if (!fits()) return VK_NULL_HANDLE;
    }
    VkImage made{};
    if (vk<PFN_vkCreateImage>("vkCreateImage")(host_.device, &info, nullptr, &made) != VK_SUCCESS) return VK_NULL_HANDLE;
    VkMemoryRequirements needs{};
    vk<PFN_vkGetImageMemoryRequirements>("vkGetImageMemoryRequirements")(host_.device, made, &needs);
    const auto memory = allocate(needs, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (!memory || vk<PFN_vkBindImageMemory>("vkBindImageMemory")(host_.device, made, memory, 0) != VK_SUCCESS ||
        !clear(made, info, stored ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)) {
      vk<PFN_vkDestroyImage>("vkDestroyImage")(host_.device, made, nullptr);
      return VK_NULL_HANDLE;
    }
    return images_[key] = made;
  }
  // Zeros, and the layout that the descriptors name. This thread records the game's commands, which are submitted later, maybe to another queue,
  // which would not see the order: so the CPU waits for it. For a second at the most: the queue may stand behind work that waits for something
  // this very thread has yet to do.
  bool clear(VkImage image, const VkImageCreateInfo& info, VkImageLayout layout) {
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pi.queueFamilyIndex = host_.family;
    VkCommandPool pool{};
    if (vk<PFN_vkCreateCommandPool>("vkCreateCommandPool")(host_.device, &pi, nullptr, &pool) != VK_SUCCESS) return false;
    command_pools_.push_back(pool);
    const VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer command{};
    if (vk<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(host_.device, &ai, &command) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vk<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer")(command, &begin) != VK_SUCCESS) return false;
    const auto barrier = vk<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier");
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {aspect(info.format), 0, 1, 0, info.arrayLayers};
    barrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    if (info.format == VK_FORMAT_D16_UNORM) {
      const VkClearDepthStencilValue zero{};
      vk<PFN_vkCmdClearDepthStencilImage>("vkCmdClearDepthStencilImage")(command, image, b.newLayout, &zero, 1, &b.subresourceRange);
    } else {
      const VkClearColorValue zero{};
      vk<PFN_vkCmdClearColorImage>("vkCmdClearColorImage")(command, image, b.newLayout, &zero, 1, &b.subresourceRange);
    }
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = b.newLayout;
    b.newLayout = layout;
    barrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    if (vk<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(command) != VK_SUCCESS) return false;
    const VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence{};
    if (vk<PFN_vkCreateFence>("vkCreateFence")(host_.device, &fi, nullptr, &fence) != VK_SUCCESS) return false;
    fences_.push_back(fence);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    {
      std::unique_lock<std::recursive_mutex> lock;
      if (host_.queue_mutex) lock = std::unique_lock(*host_.queue_mutex);
      if (vk<PFN_vkQueueSubmit>("vkQueueSubmit")(host_.queue, 1, &submit, fence) != VK_SUCCESS) return false;
    }
    vk<PFN_vkWaitForFences>("vkWaitForFences")(host_.device, 1, &fence, VK_TRUE, 1'000'000'000);
    return true;
  }

  Host host_;
  VkPhysicalDeviceProperties properties_{};
  VkPhysicalDeviceMemoryProperties memory_{};
  std::array<VkBuffer, 2> buffers_{};    // read, stored
  std::array<VkSampler, 2> samplers_{};  // plain, comparing
  std::map<ImageKey, VkImage> images_;
  std::map<std::pair<ImageKey, int>, VkImageView> views_;
  std::map<std::pair<int, bool>, VkBufferView> texels_;
  std::vector<VkDeviceMemory> memories_;
  std::vector<VkDescriptorPool> pools_;
  std::vector<VkCommandPool> command_pools_;
  std::vector<VkFence> fences_;
};
}  // namespace encore
