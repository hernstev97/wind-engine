#pragma once

#include "failure.hpp"

#include <string>
#include <utility>
#include <volk.h>
#include <wind/world/world.hpp>

namespace wind::render::detail {

// Private control flow only. Renderer catches failures at every public entry point.
[[noreturn]] inline void fail(int status, std::string code, std::string context) {
  throw Failure{{status, std::move(code), std::move(context), {}, {}}};
}

inline void check(VkResult result, const char* operation) {
  if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY) {
    fail(4, "OUT_OF_MEMORY", operation);
  }
  if (result != VK_SUCCESS) {
    fail(5, "VULKAN_ERROR", std::string(operation) + " (VkResult " + std::to_string(result) + ")");
  }
}

template <typename T> T info(VkStructureType type) {
  T value{};
  value.sType = type;
  return value;
}

} // namespace wind::render::detail
