#include "device.hpp"
#include "error.hpp"

#include <cstring>

namespace wind::render::detail {
namespace {
struct Access {
  VkPipelineStageFlags2 stage;
  VkAccessFlags2 mask;
};

Access access_for(VkImageLayout layout) {
  switch (layout) {
  case VK_IMAGE_LAYOUT_UNDEFINED:
  case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
    return {VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE};
  case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
    return {VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT};
  case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
    return {VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT};
  case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
    return {VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT};
  case VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL:
    return {VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT |
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT};
  case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
    return {VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT};
  case VK_IMAGE_LAYOUT_GENERAL:
    return {VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT};
  default:
    fail(3, "UNKNOWN_LAYOUT", "Image layout has no access policy");
  }
}
} // namespace

Buffer::~Buffer() {
  reset();
}

void Buffer::reset() noexcept {
  if (handle) {
    const Budget::Scope scope(gpu.budget);
    vmaDestroyBuffer(gpu.allocator, handle, allocation);
    handle = {};
    allocation = {};
    mapped = nullptr;
    size_bytes = 0;
  }
}

void Buffer::create(VkDeviceSize size, VkBufferUsageFlags usage, Memory memory) {
  auto config = info<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
  config.size = size;
  config.usage = usage;
  config.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VmaAllocationCreateInfo alloc{};
  if (memory == Memory::local) {
    alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    alloc.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
  } else {
    // A concurrent meadow upload can saturate the host link. Keep repeatedly
    // sampled pose and wind buffers local when the device supports mapping.
    const bool streamed = memory == Memory::upload && (usage & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    alloc.usage =
        streamed ? VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE : VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    if (memory == Memory::host_cached) {
      alloc.requiredFlags |= VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    }
    alloc.flags |= VMA_ALLOCATION_CREATE_MAPPED_BIT;
    alloc.flags |= memory == Memory::upload ? VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT
                                            : VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
  }
  VmaAllocationInfo result{};
  gpu.budget.check_result(
      vmaCreateBuffer(gpu.allocator, &config, &alloc, &handle, &allocation, &result),
      "Allocate buffer");
  mapped = result.pMappedData;
  size_bytes = size;
}

void Buffer::upload(std::span<const std::byte> bytes, VkDeviceSize offset) const {
  if (offset > size_bytes || bytes.size() > size_bytes - offset || !mapped) {
    fail(3, "BUFFER_SIZE", "Upload exceeds mapped buffer");
  }
  std::memcpy(static_cast<std::byte*>(mapped) + offset, bytes.data(), bytes.size());
  check(vmaFlushAllocation(gpu.allocator, allocation, offset, bytes.size()), "Flush upload");
}

void Buffer::invalidate() const {
  check(vmaInvalidateAllocation(gpu.allocator, allocation, 0, VK_WHOLE_SIZE),
        "Invalidate readback");
}

Image::~Image() {
  reset();
}

void Image::reset() noexcept {
  if (array_view) {
    vkDestroyImageView(gpu.handle, array_view, nullptr);
    array_view = {};
  }
  if (view) {
    vkDestroyImageView(gpu.handle, view, nullptr);
    view = {};
  }
  if (handle) {
    const Budget::Scope scope(gpu.budget);
    vmaDestroyImage(gpu.allocator, handle, allocation);
    handle = {};
    allocation = {};
    layout = VK_IMAGE_LAYOUT_UNDEFINED;
  }
}

void Image::create(VkFormat format, VkImageUsageFlags usage, VkExtent2D extent,
                   VkSampleCountFlagBits samples, std::uint32_t mip_levels, std::uint32_t layers,
                   bool array_alias, std::uint32_t depth) {
  dimensions = extent;
  const VkImageCreateInfo config{.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                 .pNext = nullptr,
                                 .flags = 0,
                                 .imageType = depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D,
                                 .format = format,
                                 .extent = {extent.width, extent.height, depth},
                                 .mipLevels = mip_levels,
                                 .arrayLayers = layers,
                                 .samples = samples,
                                 .tiling = VK_IMAGE_TILING_OPTIMAL,
                                 .usage = usage,
                                 .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
                                 .queueFamilyIndexCount = 0,
                                 .pQueueFamilyIndices = nullptr,
                                 .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
  VmaAllocationCreateInfo alloc{};
  alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
  alloc.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
  // Only the fixed set of render targets gets its own blocks. VMA pools mesh buffers.
  alloc.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
  gpu.budget.check_result(
      vmaCreateImage(gpu.allocator, &config, &alloc, &handle, &allocation, nullptr),
      "Allocate attachment");
  auto spec = info<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
  spec.image = handle;
  spec.viewType = depth > 1    ? VK_IMAGE_VIEW_TYPE_3D
                  : layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY
                               : VK_IMAGE_VIEW_TYPE_2D;
  spec.format = format;
  aspect = format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  spec.subresourceRange = {aspect, 0, mip_levels, 0, layers};
  check(vkCreateImageView(gpu.handle, &spec, nullptr, &view), "Create attachment view");
  if (array_alias) {
    spec.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    check(vkCreateImageView(gpu.handle, &spec, nullptr, &array_view), "Create array view");
  }
}

void Image::begin_attachment(VkImageLayout next) {
  // The slot fence completed all prior accesses to this image. Discard its
  // contents without waiting on unrelated shader reads from the other slot.
  detail::transition(gpu.cmd(), handle, aspect, VK_IMAGE_LAYOUT_UNDEFINED, next);
  layout = next;
}

void Image::transition(VkImageLayout next) {
  detail::transition(gpu.cmd(), handle, aspect, layout, next);
  layout = next;
}

void Image::copy_to(const Buffer& output, VkDeviceSize offset) const {
  VkBufferImageCopy copy{};
  copy.bufferOffset = offset;
  copy.imageSubresource = {aspect, 0, 0, 1};
  copy.imageExtent = {dimensions.width, dimensions.height, 1};
  vkCmdCopyImageToBuffer(gpu.cmd(), handle, layout, output.handle, 1, &copy);
}

namespace {
VkImageMemoryBarrier2 image_barrier(VkImage image, VkImageAspectFlags aspect,
                                    VkImageLayout old_layout, VkImageLayout new_layout) {
  const auto src = access_for(old_layout);
  const auto dst = access_for(new_layout);
  auto barrier = info<VkImageMemoryBarrier2>(VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2);
  // The acquire semaphore waits at BLIT. The first swapchain transition must
  // participate in that execution dependency even when discarding old pixels.
  const bool acquire =
      old_layout == VK_IMAGE_LAYOUT_UNDEFINED && new_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  barrier.srcStageMask = acquire ? VK_PIPELINE_STAGE_2_BLIT_BIT : src.stage;
  barrier.srcAccessMask = src.mask;
  barrier.dstStageMask = dst.stage;
  barrier.dstAccessMask = dst.mask;
  barrier.oldLayout = old_layout;
  barrier.newLayout = new_layout;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image;
  barrier.subresourceRange = {aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
  return barrier;
}
} // namespace

void ImageTransitions::add(Image& image, VkImageLayout next, bool discard) {
  barriers_.at(count_++) = image_barrier(image.handle, image.aspect,
                                         discard ? VK_IMAGE_LAYOUT_UNDEFINED : image.layout, next);
  image.layout = next;
}

void ImageTransitions::issue(VkCommandBuffer cmd) const {
  auto dependency = info<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
  dependency.imageMemoryBarrierCount = count_;
  dependency.pImageMemoryBarriers = barriers_.data();
  vkCmdPipelineBarrier2(cmd, &dependency);
}

void transition(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect,
                VkImageLayout old_layout, VkImageLayout new_layout) {
  const auto barrier = image_barrier(image, aspect, old_layout, new_layout);
  auto dependency = info<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
  dependency.imageMemoryBarrierCount = 1;
  dependency.pImageMemoryBarriers = &barrier;
  vkCmdPipelineBarrier2(cmd, &dependency);
}

void buffer_barrier(VkCommandBuffer cmd, const Buffer& buffer, VkPipelineStageFlags2 from,
                    VkAccessFlags2 src, VkPipelineStageFlags2 to, VkAccessFlags2 dst) {
  auto barrier = info<VkBufferMemoryBarrier2>(VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2);
  barrier.srcStageMask = from;
  barrier.srcAccessMask = src;
  barrier.dstStageMask = to;
  barrier.dstAccessMask = dst;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.buffer = buffer.handle;
  barrier.size = VK_WHOLE_SIZE;
  auto dependency = info<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
  dependency.bufferMemoryBarrierCount = 1;
  dependency.pBufferMemoryBarriers = &barrier;
  vkCmdPipelineBarrier2(cmd, &dependency);
}
} // namespace wind::render::detail
