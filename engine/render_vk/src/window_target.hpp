#pragma once

#include <span>
#include <volk.h>
#include <wind/world/world.hpp>

namespace wind::render::detail {
class Budget;
}

// Private bridge compiled only by the Vulkan module and the SDL frontend.
// Presentation and editor chrome cannot change scene commands or attachments.
namespace wind::render {
class WindowTarget {
public:
  virtual ~WindowTarget() = default;
  // A nonempty span requests a post-overlay host copy and no WSI at all.
  [[nodiscard]] virtual std::span<std::uint32_t> offscreen_pixels() noexcept = 0;
  [[nodiscard]] virtual std::span<const char* const> extensions() const noexcept = 0;
  [[nodiscard]] virtual VkSurfaceKHR surface(VkInstance instance) noexcept = 0;
  [[nodiscard]] virtual VkExtent2D extent() const noexcept = 0;
  [[nodiscard]] virtual world::Status attach(VkInstance instance, VkPhysicalDevice physical,
                                             VkDevice device, std::uint32_t family, VkQueue queue,
                                             VkFormat format, std::uint32_t images) noexcept = 0;
  [[nodiscard]] virtual world::Status overlay(VkCommandBuffer cmd) noexcept = 0;
  virtual void detach() noexcept = 0;
};
} // namespace wind::render
