#include "presenter.hpp"

#include "error.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

namespace wind::render::detail {
namespace {
constexpr VkImageUsageFlags use = VkImageUsageFlags{VK_IMAGE_USAGE_TRANSFER_DST_BIT} |
                                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                  VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

VkSurfaceFormatKHR choose_format(const Device& gpu) {
  std::uint32_t count = 0;
  check(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu.physical, gpu.surface, &count, nullptr),
        "Enumerate presentation formats");
  std::vector<VkSurfaceFormatKHR> choices(count);
  check(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu.physical, gpu.surface, &count, choices.data()),
        "Read presentation formats");
  for (const auto& format : choices) {
    if (format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
        (format.format == VK_FORMAT_B8G8R8A8_UNORM || format.format == VK_FORMAT_R8G8B8A8_UNORM)) {
      return format;
    }
  }
  fail(5, "NO_SURFACE_FORMAT", "No compatible RGBA8 or BGRA8 presentation format");
}

VkExtent2D swap_size(const VkSurfaceCapabilitiesKHR& caps, VkExtent2D requested) {
  if (caps.currentExtent.width != std::numeric_limits<std::uint32_t>::max()) {
    return caps.currentExtent;
  }
  return {std::clamp(requested.width, caps.minImageExtent.width, caps.maxImageExtent.width),
          std::clamp(requested.height, caps.minImageExtent.height, caps.maxImageExtent.height)};
}
} // namespace

Presenter::~Presenter() {
  const Budget::Scope scope(gpu_.budget);
  if (attached_) {
    target_.detach();
  }
  reset();
}

void Presenter::reset() noexcept {
  for (const auto& slot : slots_) {
    if (slot.view) {
      vkDestroyImageView(gpu_.handle, slot.view, nullptr);
    }
    if (slot.finished) {
      vkDestroySemaphore(gpu_.handle, slot.finished, nullptr);
    }
  }
  slots_.clear();
  canvas_.reset();
  readback_.reset();
  if (chain_) {
    vkDestroySwapchainKHR(gpu_.handle, chain_, nullptr);
    chain_ = VK_NULL_HANDLE;
  }
}

bool Presenter::create(VkExtent2D requested_size) {
  VkSurfaceCapabilitiesKHR caps{0, 0, {}, {}, {}, 0, 0, VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
                                0, 0};
  check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu_.physical, gpu_.surface, &caps),
        "Surface capabilities");
  const auto selected = choose_format(gpu_);
  format_ = selected.format;
  dimensions_ = swap_size(caps, requested_size);
  if (!dimensions_.width || !dimensions_.height) {
    return false;
  }
  if ((caps.supportedUsageFlags & use) != use) {
    fail(5, "INVALID_SURFACE", "Surface does not support presentation readback");
  }
  const auto requested = std::max(caps.minImageCount, 3U);
  const VkSwapchainCreateInfoKHR spec{
      .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
      .pNext = nullptr,
      .flags = 0,
      .surface = gpu_.surface,
      .minImageCount = caps.maxImageCount ? std::min(requested, caps.maxImageCount) : requested,
      .imageFormat = format_,
      .imageColorSpace = selected.colorSpace,
      .imageExtent = dimensions_,
      .imageArrayLayers = 1,
      .imageUsage = use,
      .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .queueFamilyIndexCount = 0,
      .pQueueFamilyIndices = nullptr,
      .preTransform = caps.currentTransform,
      .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
      .presentMode = VK_PRESENT_MODE_FIFO_KHR,
      .clipped = VK_TRUE,
      .oldSwapchain = VK_NULL_HANDLE};
  const auto bytes = static_cast<VkDeviceSize>(dimensions_.width) * dimensions_.height * 4U;
  gpu_.budget.guard(bytes * spec.minImageCount);
  check(vkCreateSwapchainKHR(gpu_.handle, &spec, nullptr, &chain_), "Create swapchain");
  std::uint32_t count = 0;
  check(vkGetSwapchainImagesKHR(gpu_.handle, chain_, &count, nullptr),
        "Enumerate presentation images");
  gpu_.budget.set_swapchain(count * bytes);
  std::vector<VkImage> images(count);
  check(vkGetSwapchainImagesKHR(gpu_.handle, chain_, &count, images.data()),
        "Read presentation images");
  auto view = info<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
  view.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view.format = format_;
  view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  const auto semaphore = info<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
  slots_.resize(count);
  for (std::size_t i = 0; i < count; ++i) {
    auto& slot = slots_[i];
    slot.image = images[i];
    view.image = slot.image;
    check(vkCreateImageView(gpu_.handle, &view, nullptr, &slot.view), "Presentation view");
    // Semaphore reuse follows the acquired swapchain image, not the CPU frame number.
    check(vkCreateSemaphore(gpu_.handle, &semaphore, nullptr, &slot.finished), "Present semaphore");
  }
  attach(count);
  requested_ = requested_size;
  rebuild_ = false;
  return true;
}

void Presenter::attach(std::uint32_t images) {
  // Resizing alone does not invalidate ImGui's pipeline or font textures.
  if (attached_) {
    if (format_ == overlay_format_ && images == overlay_images_) {
      return;
    }
    target_.detach();
  }
  overlay_images_ = images;
  overlay_format_ = format_;
  attached_ = true;
  if (auto result = target_.attach(gpu_.instance, gpu_.physical, gpu_.handle, gpu_.family,
                                   gpu_.queue, format_, images);
      !result) {
    gpu_.budget.check_result(VK_SUCCESS, "Initialize overlay");
    throw Failure{result};
  }
}

VkExtent2D Presenter::acquire(bool capture) {
  const auto requested = target_.extent();
  if (!requested.width || !requested.height) {
    return {};
  }
  // WSI may clamp the drawable. Compare successive requests in the same coordinate space.
  if (attached_ && (requested.width != requested_.width || requested.height != requested_.height)) {
    if (gpu_.surface) {
      rebuild_ = true;
    } else {
      reset(); // Host copies always complete before draw returns.
    }
  }
  if (!gpu_.surface) {
    const auto bytes = VkDeviceSize{requested.width} * requested.height * 4;
    if (target_.offscreen_pixels().size_bytes() != bytes) {
      fail(3, "OFFSCREEN_SIZE", "Unexpected overlay readback dimensions");
    }
    if (!canvas_.handle) {
      requested_ = dimensions_ = requested;
      format_ = VK_FORMAT_R8G8B8A8_UNORM;
      canvas_.create(format_, use, dimensions_);
      readback_.create(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, Buffer::Memory::readback);
      // ImGui requires two frame buffers. The scene and overlay share one
      // submission and we wait for its fence before reusing the canvas.
      attach(2);
    }
    return dimensions_;
  }
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (rebuild_) {
      check(vkDeviceWaitIdle(gpu_.handle), "Drain old swapchain");
      reset();
      gpu_.budget.set_swapchain(0);
    }
    if (!chain_ && !create(requested)) {
      return {};
    }
    if (capture) {
      const auto bytes = VkDeviceSize{dimensions_.width} * dimensions_.height * 4;
      if (readback_.handle && bytes != readback_.size_bytes) {
        fail(5, "WINDOW_SIZE", "Drawable size changed during pixel-exact verification");
      }
      if (!readback_.handle) {
        readback_.create(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, Buffer::Memory::readback);
      }
    }
    // A minimized WSI surface may retain a nonzero drawable and stop
    // delivering images. Return to the event loop so it can observe restore.
    constexpr std::uint64_t acquire_timeout_ns = 100'000'000;
    const auto result = vkAcquireNextImageKHR(gpu_.handle, chain_, acquire_timeout_ns, available(),
                                              VK_NULL_HANDLE, &index_);
    if (result == VK_TIMEOUT || result == VK_NOT_READY) {
      return {};
    }
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
      rebuild_ = true;
      continue;
    }
    // A suboptimal acquisition still owns a signalled semaphore. Present it
    // before replacing the swapchain at the beginning of the next frame.
    if (result == VK_SUBOPTIMAL_KHR) {
      rebuild_ = true;
    } else {
      check(result, "Acquire swapchain image");
    }
    return dimensions_;
  }
  return {}; // Another resize raced both acquisitions. Retry on the next event loop turn.
}

void Presenter::compose(const Image& color, bool capture) {
  const auto slot = chain_ ? slots_[index_] : Slot{canvas_.handle, canvas_.view, {}};
  const auto cmd = gpu_.cmd();
  transition(cmd, slot.image, VK_IMAGE_ASPECT_COLOR_BIT,
             chain_ ? VK_IMAGE_LAYOUT_UNDEFINED : canvas_.layout,
             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
  VkImageBlit blit{};
  blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  blit.dstSubresource = blit.srcSubresource;
  blit.srcOffsets[1] = {static_cast<int>(color.dimensions.width),
                        static_cast<int>(color.dimensions.height), 1};
  blit.dstOffsets[1] = {static_cast<int>(dimensions_.width), static_cast<int>(dimensions_.height),
                        1};
  vkCmdBlitImage(cmd, color.handle, color.layout, slot.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                 1, &blit, VK_FILTER_LINEAR);
  auto current = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  if (capture && chain_) {
    // Read the acquired presentation image itself before compositing editor-only UI.
    transition(cmd, slot.image, VK_IMAGE_ASPECT_COLOR_BIT, current,
               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    current = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkBufferImageCopy copy{};
    copy.imageSubresource = blit.dstSubresource;
    copy.imageExtent = {dimensions_.width, dimensions_.height, 1};
    vkCmdCopyImageToBuffer(cmd, slot.image, current, readback_.handle, 1, &copy);
    buffer_barrier(cmd, readback_, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  }
  transition(cmd, slot.image, VK_IMAGE_ASPECT_COLOR_BIT, current,
             VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  auto target = info<VkRenderingAttachmentInfo>(VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO);
  target.imageView = slot.view;
  target.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  target.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  target.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  auto rendering = info<VkRenderingInfo>(VK_STRUCTURE_TYPE_RENDERING_INFO);
  rendering.renderArea.extent = dimensions_;
  rendering.layerCount = 1;
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachments = &target;
  vkCmdBeginRendering(cmd, &rendering);
  const auto result = target_.overlay(cmd);
  vkCmdEndRendering(cmd);
  if (!result) {
    gpu_.budget.check_result(VK_SUCCESS, "Draw overlay");
    throw Failure{result};
  }
  if (chain_) {
    transition(cmd, slot.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
               VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
  } else {
    canvas_.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    canvas_.transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    canvas_.copy_to(readback_, 0);
    buffer_barrier(cmd, readback_, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  }
}

void Presenter::present() {
  if (!chain_) {
    return;
  }
  auto present = info<VkPresentInfoKHR>(VK_STRUCTURE_TYPE_PRESENT_INFO_KHR);
  present.waitSemaphoreCount = 1;
  present.pWaitSemaphores = &slots_[index_].finished;
  present.swapchainCount = 1;
  present.pSwapchains = &chain_;
  present.pImageIndices = &index_;
  const auto result = vkQueuePresentKHR(gpu_.queue, &present);
  if (result == VK_ERROR_OUT_OF_DATE_KHR) {
    rebuild_ = true;
    return;
  }
  if (result == VK_SUBOPTIMAL_KHR) {
    rebuild_ = true;
  } else {
    check(result, "Present frame");
  }
  ++gpu_.metrics.presented_frames;
}

void Presenter::read(Readback* capture) const {
  if (!chain_) {
    readback_.invalidate();
    std::memcpy(target_.offscreen_pixels().data(), readback_.mapped, readback_.size_bytes);
    ++gpu_.metrics.presented_frames;
    return;
  }
  if (!capture) {
    return;
  }
  readback_.invalidate();
  capture->presented_cols = dimensions_.width;
  capture->presented_rows = dimensions_.height;
  auto& rgba = capture->presented_rgba;
  rgba.resize(readback_.size_bytes / 4);
  std::memcpy(rgba.data(), readback_.mapped, readback_.size_bytes);
  if (format_ == VK_FORMAT_B8G8R8A8_UNORM) {
    for (auto& pixel : rgba) {
      pixel = (pixel & 0xff00ff00U) | ((pixel & 0x00ff0000U) >> 16U) | ((pixel & 0xffU) << 16U);
    }
  }
  if (dimensions_.width == capture->cols && dimensions_.height == capture->rows &&
      rgba != capture->rgba) {
    fail(3, "PRESENTATION_MISMATCH", "Presentation RGB does not match the scene attachment");
  }
}

} // namespace wind::render::detail
