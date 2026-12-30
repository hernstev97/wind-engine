#pragma once

#include "device.hpp"
#include "geometry.hpp"

#include <wind/placement/meadow_packer.hpp>

namespace wind::render::detail {

struct GrassBuffers final {
  // Each seven-vertex strip needs two repeated endpoints between leaves.
  static constexpr std::uint32_t vertices = 3 * 9 - 2, detail_vertices = 18 * 9 - 2;
  static constexpr float detail_range_m = 20;
  struct DrawIndex {
    std::uint32_t index, id;
  };
  using Meadow = placement::MeadowInstancePacker;
  GrassBuffers(Device& device, const Meadow& meadow, bool direct_draw);
  void prepare(const View& view, const Meadow& meadow, bool capture);
  void upload() const;
  void cull(VkPipeline classify, VkPipeline compact, bool capture) const;
  void draw(VkPipeline pipeline) const;
  void shadows(VkPipeline pipeline) const;
  void finish(const Meadow* meadow, Readback* output);

  Device& gpu;
  Buffer transfer, instances, bends, visible, parameters, runs, command, readback, tips;
  std::vector<placement::PackedGrassInstance> previous;
  std::vector<std::array<float, 2>> wind;
  std::vector<VkBufferCopy> changes;
  const bool direct;
  std::uint32_t capacity{}, count{}, blocks{}, max_blocks{}, previous_count{};
  Vec3 last_eye{};
  std::uint32_t last_ring_fade{};
  bool seeded{};
  std::array<std::uint32_t, 2> reference_count{};
  std::vector<std::uint32_t> reference;
  std::vector<DrawIndex> indices;
};

} // namespace wind::render::detail
