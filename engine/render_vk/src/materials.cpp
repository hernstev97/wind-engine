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
#include <vector>

namespace wind::render::detail {
void ScenePass::load_ground_pack() {
  auto next = std::make_unique<GroundPack>();
  const auto imported = asset_root_ / "imported";
  constexpr std::array<std::string_view, 3> names{river_materials[6], river_materials[7],
                                                  river_materials[8]};
  const bool share_path = materials_ && materials_->images[2] && materials_->images[3];
  next->shared_path = share_path;
  // 3 color + 3 normal + optional 2 path (stony_dirt_path, shared when materials_ exists) + 3 disp.
  const VkDeviceSize rgba_count = share_path ? 6U : 8U;
  const VkDeviceSize rgba_total = rgba_count * assets::map_bytes;
  const VkDeviceSize disp_total = VkDeviceSize{3} * assets::disp_bytes;
  next->transfer = std::make_unique<Buffer>(gpu);
  next->transfer->create(rgba_total + disp_total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                         Buffer::Memory::host_cached);
  auto* dst = static_cast<char*>(next->transfer->mapped);

  std::array<std::future<world::Status>, 9> jobs;
  for (std::size_t i = 0; i < 3; ++i) {
    jobs[i] = std::async(std::launch::async, [&, i] {
      return assets::load_nature_map(imported, names[i], false,
                                     {dst + i * assets::map_bytes, assets::map_bytes});
    });
    jobs[3 + i] = std::async(std::launch::async, [&, i] {
      return assets::load_nature_map(imported, names[i], true,
                                     {dst + (3 + i) * assets::map_bytes, assets::map_bytes});
    });
    jobs[6 + i] = std::async(std::launch::async, [&, i] {
      return assets::load_nature_disp(
          imported, names[i], {dst + rgba_total + i * assets::disp_bytes, assets::disp_bytes});
    });
  }
  std::future<world::Status> path_job;
  if (!share_path) {
    path_job = std::async(std::launch::async, [&] {
      return assets::load_pack_ground(asset_root_, {dst + 6 * assets::map_bytes, assets::map_bytes},
                                      {dst + 7 * assets::map_bytes, assets::map_bytes});
    });
  }
  for (auto& job : jobs) {
    if (auto status = job.get(); !status) {
      throw Failure{std::move(status)};
    }
  }
  if (!share_path) {
    if (auto status = path_job.get(); !status) {
      throw Failure{std::move(status)};
    }
  }
  const auto make_rgba = [&](bool srgb) {
    auto img = std::make_shared<Image>(gpu);
    img->create(srgb ? VK_FORMAT_R8G8B8A8_SRGB : rgba8,
                VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                {assets::resolution, assets::resolution}, VK_SAMPLE_COUNT_1_BIT, assets::mip_count);
    return img;
  };
  for (std::size_t i = 0; i < 3; ++i) {
    next->color[i] = make_rgba(true);
    next->normal[i] = make_rgba(false);
    next->disp[i] = std::make_unique<Image>(gpu);
    next->disp[i]->create(
        VK_FORMAT_R8_UNORM, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        {assets::resolution, assets::resolution}, VK_SAMPLE_COUNT_1_BIT, assets::mip_count);
  }
  if (share_path) {
    next->path_color = materials_->images[2];
    next->path_normal = materials_->images[3];
  } else {
    next->path_color = make_rgba(true);
    next->path_normal = make_rgba(false);
  }
  check(vmaFlushAllocation(gpu.allocator, next->transfer->allocation, 0, VK_WHOLE_SIZE),
        "Flush ground pack");
  ground_pack_ = std::move(next);
}

void ScenePass::upload_ground_pack() {
  if (!ground_pack_ || !ground_pack_->transfer) {
    return;
  }
  const auto upload_mips = [&](Image& image, VkDeviceSize& offset, std::uint32_t bpp) {
    std::array<VkBufferImageCopy, assets::mip_count> copies{};
    for (std::uint32_t i = 0; i < copies.size(); ++i) {
      const auto side = assets::resolution >> i;
      copies[i].bufferOffset = offset;
      copies[i].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1};
      copies[i].imageExtent = {side, side, 1};
      offset += VkDeviceSize{side} * side * bpp;
    }
    image.transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdCopyBufferToImage(gpu.cmd(), ground_pack_->transfer->handle, image.handle, image.layout,
                           copies.size(), copies.data());
    image.transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  };
  VkDeviceSize offset = 0;
  for (auto& img : ground_pack_->color) {
    upload_mips(*img, offset, 4U);
  }
  for (auto& img : ground_pack_->normal) {
    upload_mips(*img, offset, 4U);
  }
  if (!ground_pack_->shared_path) {
    upload_mips(*ground_pack_->path_color, offset, 4U);
    upload_mips(*ground_pack_->path_normal, offset, 4U);
  }
  for (auto& img : ground_pack_->disp) {
    upload_mips(*img, offset, 1U);
  }
  frames_[gpu.index].ground_upload = std::move(ground_pack_->transfer);
}

void ScenePass::load_river() {
  if (!ground_pack_) {
    load_ground_pack();
  }
  auto next = std::make_unique<River>();
  const auto root = asset_root_ / "imported";
  for (std::size_t i = 0; i < next->rocks.size(); ++i) {
    if (auto status = assets::load_rock(root, river_materials[i], next->rocks[i]); !status) {
      throw Failure{std::move(status)};
    }
  }
  // Load only the 6 rock scan map pairs (0..5); ground sets (6..8) share ground_pack_.
  constexpr std::size_t rock_layers = 6;
  next->transfer = std::make_unique<Buffer>(gpu);
  next->transfer->create(2 * rock_layers * assets::map_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                         Buffer::Memory::host_cached);
  auto* dst = static_cast<char*>(next->transfer->mapped);
  for (std::size_t m = 0; m < 2; ++m) {
    std::array<std::future<world::Status>, rock_layers> reads;
    for (std::size_t i = 0; i < rock_layers; ++i) {
      reads[i] = std::async(std::launch::async, [&, m, i] {
        return assets::load_nature_map(
            root, river_materials[i], m != 0,
            {dst + (m * rock_layers + i) * assets::map_bytes, assets::map_bytes});
      });
    }
    for (auto& read : reads) {
      if (auto status = read.get(); !status) {
        throw Failure{std::move(status)};
      }
    }
    for (std::size_t i = 0; i < rock_layers; ++i) {
      auto img = std::make_shared<Image>(gpu);
      img->create(m == 0 ? VK_FORMAT_R8G8B8A8_SRGB : rgba8,
                  VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                  {assets::resolution, assets::resolution}, VK_SAMPLE_COUNT_1_BIT,
                  assets::mip_count);
      next->maps[m][i] = std::move(img);
    }
    for (std::size_t i = 0; i < 3; ++i) {
      next->maps[m][6 + i] = m == 0 ? ground_pack_->color[i] : ground_pack_->normal[i];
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
  constexpr std::size_t rock_layers = 6;
  VkDeviceSize offset = 0;
  for (auto& channel : river_->maps) {
    for (std::size_t k = 0; k < rock_layers; ++k) {
      auto& image = *channel[k];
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
  auto next = std::make_unique<Materials>();
  if (auto result = assets::load(asset_root_, next->package); !result) {
    throw Failure{std::move(result)};
  }
  const bool share_path = ground_pack_ && ground_pack_->path_color && ground_pack_->path_normal;
  next->shared_path = share_path;
  const std::size_t upload_count = share_path ? 2U : assets::maps.size();
  next->transfer = std::make_unique<Buffer>(gpu);
  next->transfer->create(assets::map_bytes * upload_count, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                         Buffer::Memory::host_cached);
  // Disjoint slices in a cacheable staging allocation. Digest the very bytes
  // that will be uploaded (and still verify shared path maps if ground_pack_ loaded first).
  auto* dst = static_cast<char*>(next->transfer->mapped);
  std::array<std::future<bool>, assets::maps.size()> reads;
  for (std::size_t i = 0; i < reads.size(); ++i) {
    reads[i] = std::async(std::launch::async, [&, i] {
      const auto path = asset_root_ / "pack" / assets::maps[i];
      if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path))) {
        return false;
      }
      std::ifstream input(path, std::ios::binary);
      if (i < upload_count) {
        auto* out = dst + i * assets::map_bytes;
        return input.read(out, assets::map_bytes) &&
               input.peek() == std::char_traits<char>::eof() && !input.bad() &&
               assets::digest({out, assets::map_bytes}) == next->package.hashes[i];
      }
      std::vector<char> verify_buf(assets::map_bytes);
      return input.read(verify_buf.data(), assets::map_bytes) &&
             input.peek() == std::char_traits<char>::eof() && !input.bad() &&
             assets::digest({verify_buf.data(), assets::map_bytes}) == next->package.hashes[i];
    });
  }
  for (std::size_t i = 0; i < reads.size(); ++i) {
    if (!reads[i].get()) {
      fail(2, "ASSET_HASH",
           std::string(i < 2 ? "boulder_01: " : "stony_dirt_path: ") + assets::maps[i]);
    }
    if (i < upload_count) {
      const auto format = i % 2 == 0 ? VK_FORMAT_R8G8B8A8_SRGB : rgba8;
      next->images[i] = std::make_shared<Image>(gpu);
      next->images[i]->create(format, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                              {assets::resolution, assets::resolution}, VK_SAMPLE_COUNT_1_BIT,
                              assets::mip_count);
    } else {
      next->images[i] = i == 2 ? ground_pack_->path_color : ground_pack_->path_normal;
    }
  }
  check(vmaFlushAllocation(gpu.allocator, next->transfer->allocation, 0, VK_WHOLE_SIZE),
        "Flush PBR transfer");
  materials_ = std::move(next);
}

void ScenePass::upload_materials() const {
  if (!materials_ || !materials_->transfer) {
    return;
  }
  const std::size_t upload_count = materials_->shared_path ? 2U : materials_->images.size();
  VkDeviceSize offset = 0;
  for (std::size_t k = 0; k < upload_count; ++k) {
    auto& image = *materials_->images[k];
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
