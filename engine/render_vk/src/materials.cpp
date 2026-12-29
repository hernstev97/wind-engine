#include "error.hpp"
#include "scene_pass.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <span>
#include <string>
#include <utility>

namespace wind::render::detail {
void ScenePass::load_river() {
  auto next = std::make_unique<River>();
  const auto root = asset_root_ / "imported";
  for (std::size_t i = 0; i < next->rocks.size(); ++i) {
    if (auto status = assets::load_rock(root, river_materials[i], next->rocks[i]); !status) {
      throw Failure{std::move(status)};
    }
  }
  constexpr auto layers = river_materials.size();
  next->transfer = std::make_unique<Buffer>(gpu);
  next->transfer->create(2 * layers * assets::map_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                         Buffer::Memory::host_cached);
  auto* dst = static_cast<char*>(next->transfer->mapped);
  for (std::size_t m = 0; m < 2; ++m) {
    std::array<std::future<world::Status>, layers> reads;
    for (std::size_t i = 0; i < layers; ++i) {
      reads[i] = std::async(std::launch::async, [&, m, i] {
        return assets::load_nature_map(
            root, river_materials[i], m != 0,
            {dst + (m * layers + i) * assets::map_bytes, assets::map_bytes});
      });
    }
    for (auto& read : reads) {
      if (auto status = read.get(); !status) {
        throw Failure{std::move(status)};
      }
    }
    for (auto& map : next->maps[m]) {
      map = std::make_unique<Image>(gpu);
      map->create(m == 0 ? VK_FORMAT_R8G8B8A8_SRGB : rgba8,
                  VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                  {assets::resolution, assets::resolution}, VK_SAMPLE_COUNT_1_BIT,
                  assets::mip_count);
    }
  }
  check(vmaFlushAllocation(gpu.allocator, next->transfer->allocation, 0, VK_WHOLE_SIZE),
        "Flush river materials");
  river_ = std::move(next);
}

void ScenePass::upload_river() {
  if (!river_ || !river_->transfer) {
    return;
  }
  VkDeviceSize offset = 0;
  for (auto& channel : river_->maps) {
    for (auto& map : channel) {
      auto& image = *map;
      std::array<VkBufferImageCopy, assets::mip_count> copies{};
      for (std::uint32_t i = 0; i < copies.size(); ++i) {
        const auto mip = i;
        const auto side = assets::resolution >> mip;
        copies[i].bufferOffset = offset;
        copies[i].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
        copies[i].imageExtent = {side, side, 1};
        offset += VkDeviceSize{side} * side * 4;
      }
      image.transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
      vkCmdCopyBufferToImage(gpu.cmd(), river_->transfer->handle, image.handle, image.layout,
                             copies.size(), copies.data());
      image.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
  }
  frames_[gpu.index].river_upload = std::move(river_->transfer);
}

void ScenePass::load_materials() {
  auto next = std::make_unique<Materials>(gpu);
  if (auto result = assets::load(asset_root_, next->package); !result) {
    throw Failure{std::move(result)};
  }
  next->transfer = std::make_unique<Buffer>(gpu);
  next->transfer->create(assets::map_bytes * assets::maps.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                         Buffer::Memory::host_cached);
  // Four disjoint slices in a cacheable staging allocation. Digest the very
  // bytes that will be uploaded. Only the render thread calls Vulkan or VMA.
  auto* dst = static_cast<char*>(next->transfer->mapped);
  std::array<std::future<bool>, assets::maps.size()> reads;
  for (std::size_t i = 0; i < reads.size(); ++i) {
    reads[i] = std::async(std::launch::async, [&, i] {
      const auto path = asset_root_ / "pack" / assets::maps[i];
      if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path))) {
        return false;
      }
      std::ifstream input(path, std::ios::binary);
      auto* out = dst + i * assets::map_bytes;
      return input.read(out, assets::map_bytes) && input.peek() == std::char_traits<char>::eof() &&
             !input.bad() && assets::digest({out, assets::map_bytes}) == next->package.hashes[i];
    });
  }
  for (std::size_t i = 0; i < reads.size(); ++i) {
    if (!reads[i].get()) {
      fail(2, "ASSET_HASH",
           std::string(i < 2 ? "boulder_01: " : "stony_dirt_path: ") + assets::maps[i]);
    }
    const auto format = i % 2 == 0 ? VK_FORMAT_R8G8B8A8_SRGB : rgba8;
    next->images[i].create(format, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                           {assets::resolution, assets::resolution}, VK_SAMPLE_COUNT_1_BIT,
                           assets::mip_count);
  }
  check(vmaFlushAllocation(gpu.allocator, next->transfer->allocation, 0, VK_WHOLE_SIZE),
        "Flush PBR transfer");
  materials_ = std::move(next);
}

void ScenePass::upload_materials() const {
  if (!materials_ || !materials_->transfer) {
    return;
  }
  VkDeviceSize offset = 0;
  for (auto& image : materials_->images) {
    std::array<VkBufferImageCopy, assets::mip_count> copies{};
    for (std::uint32_t mip = 0; mip < copies.size(); ++mip) {
      auto side = assets::resolution >> mip;
      copies[mip].bufferOffset = offset;
      copies[mip].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
      copies[mip].imageExtent = {side, side, 1};
      offset += VkDeviceSize{side} * side * 4U;
    }
    image.transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdCopyBufferToImage(gpu.cmd(), materials_->transfer->handle, image.handle, image.layout,
                           copies.size(), copies.data());
    image.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  }
}
} // namespace wind::render::detail
