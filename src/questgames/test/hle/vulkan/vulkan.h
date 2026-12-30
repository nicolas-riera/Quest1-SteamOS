// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <vulkan/vulkan.h>
namespace venture::vulkan {
inline std::uint32_t host_queue_index(VkDevice, std::uint32_t, std::uint32_t index) { return index; }
}
