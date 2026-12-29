#include "error.hpp"
#include "scene_pass.hpp"

#include <algorithm>

namespace wind::render::detail {
namespace {
constexpr auto compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr auto read = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
constexpr auto write = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;

// Disjoint rectangles in one GENERAL atlas. A new level may start only
// after its source is visible. The same dependency protects in-place merges.
void pyramid_barrier(VkCommandBuffer cmd) {
  auto barrier = info<VkMemoryBarrier2>(VK_STRUCTURE_TYPE_MEMORY_BARRIER_2);
  barrier.srcStageMask = barrier.dstStageMask = compute;
  barrier.srcAccessMask = write;
  barrier.dstAccessMask = read | write | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
  auto dep = info<VkDependencyInfo>(VK_STRUCTURE_TYPE_DEPENDENCY_INFO);
  dep.memoryBarrierCount = 1;
  dep.pMemoryBarriers = &barrier;
  vkCmdPipelineBarrier2(cmd, &dep);
}
} // namespace

void ScenePass::optics(const Frame& frame, bool capture) {
  struct Push {
    std::uint32_t cols, rows, flags, level;
    float seconds;
    std::uint32_t reset;
  };
  Push push{extent.width,
            extent.height,
            (frame.effects.bloom ? 1U : 0U) | (frame.effects.auto_exposure ? 2U : 0U) |
                (frame.effects.agx ? 4U : 0U) | (history_.valid ? 8U : 0U),
            0,
            std::clamp(frame.exposure_dt_s, 0.F, .1F),
            adapted_ ? 0U : 1U};
  const auto cmd = gpu.cmd();
  const auto constants = [&] { vkCmdPushConstants(cmd, layout_, stages, 0, sizeof(push), &push); };
  constants();
  if (frame.effects.auto_exposure) {
    buffer_barrier(cmd, exposure, compute | VK_PIPELINE_STAGE_2_COPY_BIT,
                   read | write | VK_ACCESS_2_TRANSFER_READ_BIT, compute, read | write);
    dispatch(meter_, 1, 1);
    buffer_barrier(cmd, exposure, compute, write, compute | VK_PIPELINE_STAGE_2_COPY_BIT,
                   read | VK_ACCESS_2_TRANSFER_READ_BIT);
    if (capture) {
      const VkBufferCopy copy{0, 0, exposure.size_bytes};
      vkCmdCopyBuffer(cmd, exposure.handle, meter_readback.handle, 1, &copy);
    }
  }
  adapted_ = frame.effects.auto_exposure;
  if (bloom.layout != VK_IMAGE_LAYOUT_GENERAL) {
    bloom.transition(VK_IMAGE_LAYOUT_GENERAL);
  }
  if (frame.effects.bloom) {
    pyramid_barrier(cmd);
    const auto filter = [&](VkPipeline pipeline, unsigned level) {
      push.level = level;
      constants();
      const auto step = 32U << level;
      dispatch(pipeline, (extent.width + step - 1) / step, (extent.height + step - 1) / step);
      pyramid_barrier(cmd);
    };
    for (unsigned i = 0; i < bloom_levels; ++i) {
      filter(down_, i);
    }
    for (unsigned i = bloom_levels - 1; i > 0; --i) {
      filter(up_, i - 1);
    }
  }
}
// Captures drain the queue first. Probe one column of the real volume
// and one texel from each disjoint HDR mip outside the timed interval.
void ScenePass::read_optics(const Effects& effects) {
  const auto cmd = gpu.cmd();
  if (effects.fog) {
    froxels.transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    const VkBufferImageCopy column{8,
                                   0,
                                   0,
                                   {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                   {fog_grid.width / 2, fog_grid.height / 2, 0},
                                   {1, 1, fog_slices}};
    vkCmdCopyImageToBuffer(cmd, froxels.handle, froxels.layout, meter_readback.handle, 1, &column);
  }
  if (effects.bloom) {
    bloom.transition(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    std::array<VkBufferImageCopy, bloom_levels> samples{};
    const auto cols = (extent.width + 3) / 4;
    int y = 0;
    for (unsigned i = 0; i < bloom_levels; ++i) {
      samples[i] = {
          VkDeviceSize{8} * (fog_slices + i + 1), 0,        0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
          {i ? static_cast<int>(cols) : 0, y, 0}, {1, 1, 1}};
      if (i) {
        const auto stride = 4U << i;
        y += static_cast<int>((extent.height + stride - 1) / stride);
      }
    }
    vkCmdCopyImageToBuffer(cmd, bloom.handle, bloom.layout, meter_readback.handle, bloom_levels,
                           samples.data());
  }
  buffer_barrier(cmd, meter_readback, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                 VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
}
} // namespace wind::render::detail
