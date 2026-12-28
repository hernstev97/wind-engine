#pragma once

#include "device.hpp"

#include <vector>

namespace wind::render::detail {

class Presenter final {
public:
  Presenter(Device& device, WindowTarget& target)
      : gpu_(device), target_(target), canvas_(device), readback_(device) {}
  ~Presenter();
  Presenter(const Presenter&) = delete;
  Presenter& operator=(const Presenter&) = delete;
  Presenter(Presenter&&) = delete;
  Presenter& operator=(Presenter&&) = delete;

  [[nodiscard]] VkExtent2D acquire(bool capture);
  void compose(const Image& color, bool capture);
  void present();
  void read(Readback* capture) const;
  [[nodiscard]] VkSemaphore available() const {
    return gpu_.current().available;
  }
  [[nodiscard]] VkSemaphore finished() const {
    return chain_ ? slots_[index_].finished : VK_NULL_HANDLE;
  }

private:
  struct Slot {
    VkImage image{};
    VkImageView view{};
    VkSemaphore finished{};
  };
  Device& gpu_;
  WindowTarget& target_;
  Image canvas_;
  Buffer readback_;
  VkSwapchainKHR chain_{};
  VkExtent2D requested_{}, dimensions_{};
  VkFormat format_{};
  std::vector<Slot> slots_;
  std::uint32_t index_{}, overlay_images_{};
  VkFormat overlay_format_{};
  bool rebuild_{}, attached_{};

  bool create(VkExtent2D requested_size);
  void attach(std::uint32_t images);
  void reset() noexcept;
};

} // namespace wind::render::detail
