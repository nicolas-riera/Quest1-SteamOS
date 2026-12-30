// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <memory>
#include <mutex>
#include <vulkan/vulkan.h>
namespace venture::gfx {
inline std::shared_ptr<std::recursive_mutex> queue_mutex(VkQueue) {
  static const auto one = std::make_shared<std::recursive_mutex>();
  return one;
}
}
