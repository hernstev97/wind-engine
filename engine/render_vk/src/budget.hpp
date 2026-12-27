#pragma once

#include <array>
#include <cstdint>
#include <vector>
#include <volk.h>
#include <wind/render/renderer.hpp>

namespace wind::render::detail {

// Installed in VMA's function table and the editor overlay's Vulkan dispatcher.
// The hooks see the driver's exact block size, including allocator slack.
class Budget final {
public:
  void init(VkPhysicalDevice physical, VkDevice device, Metrics& metrics, std::uint64_t cap);
  void guard(std::uint64_t extra_swapchain = 0);
  void set_swapchain(std::uint64_t bytes);
  void check_result(VkResult result, const char* operation) const;
  [[nodiscard]] bool failed() const noexcept {
    return failure_ != Failure::none;
  }

  // Vulkan memory callbacks have no user-data parameter. Scope the dispatch to
  // the thread performing the operation, never to a process-wide world instance.
  class Scope {
  public:
    explicit Scope(Budget& budget) noexcept;
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    Scope(Scope&&) = delete;
    Scope& operator=(Scope&&) = delete;

  private:
    Budget* previous_;
  };

  static VKAPI_ATTR VkResult VKAPI_CALL allocate(VkDevice device, const VkMemoryAllocateInfo* info,
                                                 const VkAllocationCallbacks* callbacks,
                                                 VkDeviceMemory* memory) noexcept;
  static VKAPI_ATTR void VKAPI_CALL release(VkDevice device, VkDeviceMemory memory,
                                            const VkAllocationCallbacks* callbacks) noexcept;

private:
  enum class Failure : std::uint8_t { none, cap, oom };
  struct Block {
    VkDeviceMemory handle;
    VkDeviceSize bytes;
    std::uint32_t heap;
  };
  [[nodiscard]] bool fits(std::uint64_t size, std::uint32_t heap) noexcept;
  VkPhysicalDevice physical_{};
  VkDevice device_{};
  Metrics* metrics_{};
  VkPhysicalDeviceMemoryProperties memory_{};
  std::array<std::uint64_t, VK_MAX_MEMORY_HEAPS> allocated_{};
  std::uint32_t primary_{};
  std::uint64_t cap_{}, swapchain_{};
  std::vector<Block> blocks_;
  Failure failure_{};
};
} // namespace wind::render::detail
