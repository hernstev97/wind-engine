#pragma once

#include "device.hpp"
#include "geometry.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>

namespace wind::render::detail {

struct WindVolumeDomain {
  Vec3 origin{};
  Vec3 span{64.0F, 64.0F, 16.0F};
};

// Revision-local 3D solid/bluffness obstacle volume and ground surface elevation
// rasterized strictly from TerrainChunkMesh triangles and rock/cliff solids.
struct WindObstacles {
  static constexpr std::uint32_t dim_xy = 128;
  static constexpr std::uint32_t dim_z = 32;
  static constexpr std::uint32_t vol_xy = 64;
  static constexpr std::uint32_t vol_z = 16;
  static constexpr std::size_t max_probes = 16;
  static constexpr std::size_t schedule_rows = 70; // 6 header + 16*3 gusts + 16 probes

  explicit WindObstacles(Device& device) : volume(device), ground(device) {}

  Image volume; // 128x128x32 R8_UNORM (bluff/solid mask)
  Image ground; // 128x128 R32_SFLOAT (local terrain Z for log-law AGL)
  std::unique_ptr<Buffer> transfer;
  WindVolumeDomain domain{};

  void build(const Frame& frame, const assets::Scan* boulder, std::span<const assets::Rock> rocks);
  void upload(VkCommandBuffer cmd);
};

// Uploads wind::nature::WindField schedule + optional probe coordinates to the
// flight-local schedule buffer. Zero steady-state heap allocations.
void pack_wind_schedule(const Frame& frame, const WindVolumeDomain& domain, const Buffer& target,
                        bool ground_pack);

} // namespace wind::render::detail
