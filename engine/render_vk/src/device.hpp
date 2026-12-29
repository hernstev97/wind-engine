#pragma once

#include "budget.hpp"
#include "window_target.hpp"

#include <array>
#include <cstdint>
#include <mutex>
#include <span>
#include <vk_mem_alloc.h>

namespace wind::render::detail {

struct Device final {
  explicit Device(Metrics& state) : metrics(state) {}
  ~Device();
  Device(const Device&) = delete;
  Device& operator=(const Device&) = delete;
  Device(Device&&) = delete;
  Device& operator=(Device&&) = delete;

  void init(const Options& options, WindowTarget* window);
  void validate() const;
  void sync_probe();
  void begin() const;
  void submit(VkSemaphore acquired, VkSemaphore finished) const;
  void retire() const;

  Metrics& metrics;
  mutable std::mutex diagnostic_mutex;
  bool loader_ready{}, anisotropy{}, extended_storage{}, independent_blend{};
  VkInstance instance{};
  VkDebugUtilsMessengerEXT messenger{};
  VkSurfaceKHR surface{};
  VkPhysicalDevice physical{};
  VkPhysicalDeviceProperties properties{};
  VkDevice handle{};
  std::uint32_t family{};
  VkQueue queue{};
  VmaAllocator allocator{};
  static constexpr std::uint32_t flight_count = 2;
  struct Flight {
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    VkFence fence{};
    VkSemaphore available{};
    VkQueryPool times{};
    std::array<std::uint32_t, 22> sph_stages{};
    std::uint32_t sph_queries{};
    bool time_fog{}, time_contacts{}, time_gi{}, time_grass{}, time_field{}, profile{true};
  };
  std::array<Flight, flight_count> flights{};
  std::uint32_t index{};
  [[nodiscard]] const Flight& current() const {
    return flights[index];
  }
  [[nodiscard]] VkCommandBuffer cmd() const {
    return current().cmd;
  }
  [[nodiscard]] VkQueryPool times() const {
    return current().times;
  }
  static constexpr std::uint32_t gi_end = 15 + 22;
  static constexpr std::uint32_t contact_end = gi_end + 1;
  static constexpr std::uint32_t fog_end = contact_end + 1;
  static constexpr std::uint32_t query_count = fog_end + 1;
  std::uint32_t timestamp_bits{};
  Budget budget;

private:
  void create_instance(bool validation, WindowTarget* window);
  void pick_device();
  void create_device();
};

[[nodiscard]] VkPipeline make_compute(Device& gpu, VkPipelineLayout layout, const char* name,
                                      std::span<const std::uint32_t> code);

struct Buffer final {
  explicit Buffer(Device& device) : gpu(device) {}
  ~Buffer();
  void reset() noexcept;
  Buffer(const Buffer&) = delete;
  Buffer& operator=(const Buffer&) = delete;
  Buffer(Buffer&&) = delete;
  Buffer& operator=(Buffer&&) = delete;

  enum class Memory : std::uint8_t { upload, readback, host_cached, local };
  void create(VkDeviceSize size, VkBufferUsageFlags usage, Memory memory);
  void upload(std::span<const std::byte> bytes, VkDeviceSize offset = 0) const;
  void invalidate() const;

  Device& gpu;
  VkBuffer handle{};
  VmaAllocation allocation{};
  void* mapped{};
  VkDeviceSize size_bytes{};
};

struct Image final {
  explicit Image(Device& device) : gpu(device) {}
  ~Image();
  void reset() noexcept;
  Image(const Image&) = delete;
  Image& operator=(const Image&) = delete;
  Image(Image&&) = delete;
  Image& operator=(Image&&) = delete;

  void create(VkFormat format, VkImageUsageFlags usage, VkExtent2D extent,
              VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT, std::uint32_t mip_levels = 1,
              std::uint32_t layers = 1, bool array_alias = false, std::uint32_t depth = 1);
  // Only for cleared or fully overwritten attachments owned by a retired flight.
  void begin_attachment(VkImageLayout next);
  void transition(VkImageLayout next);
  void copy_to(const Buffer& output, VkDeviceSize offset) const;

  Device& gpu;
  VkExtent2D dimensions{};
  VkImage handle{};
  VmaAllocation allocation{};
  VkImageView view{}, array_view{};
  VkImageAspectFlags aspect{};
  VkImageLayout layout{VK_IMAGE_LAYOUT_UNDEFINED};
};

// Each image may occur once in a batch. Issue before its next use.
class ImageTransitions {
public:
  void add(Image& image, VkImageLayout next, bool discard = false);
  void issue(VkCommandBuffer cmd) const;

private:
  std::array<VkImageMemoryBarrier2, 16> barriers_;
  std::uint32_t count_{};
};

void transition(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
                VkImageLayout old_layout, VkImageLayout new_layout);
void buffer_barrier(VkCommandBuffer cmd, const Buffer& buffer, VkPipelineStageFlags2 from,
                    VkAccessFlags2 src, VkPipelineStageFlags2 to, VkAccessFlags2 dst);

} // namespace wind::render::detail
