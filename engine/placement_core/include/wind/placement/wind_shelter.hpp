#pragma once

#include <cstdint>
#include <span>
#include <vector>
#include <wind/nature/meadow.hpp>
#include <wind/world/world.hpp>

namespace wind::placement {

// Compact 3D solid wind obstacle (e.g. a scanned cliff or river boulder).
struct WindObstacle {
  world::Vec3 center_m{};
  float radius_m{};
  float half_z_m{};
};

// Rasterized 3D solid obstacle field built strictly from TerrainChunkMesh
// triangles and discrete rock volumes. Fixed-size after build() for zero
// steady-state allocations during camera ring updates.
class WindShelterGrid {
public:
  static constexpr std::uint32_t dim_xy = 128;
  static constexpr std::uint32_t dim_z = 32;
  static constexpr float min_shelter = 0.40F;

  // Builds the 3D obstacle volume from scene chunks (triangles only),
  // rock/boulder placements and optional extra obstacles.
  [[nodiscard]] nature::Status build(const world::Snapshot& scene,
                                     std::span<const WindObstacle> obstacles = {}) noexcept;

  // Evaluates upwind aerodynamic shelter in [min_shelter, 1.0] at world XY
  // and canopy offset above local terrain surface for a given wind vector.
  [[nodiscard]] float sample(float world_x_m, float world_y_m, float canopy_z_m,
                             nature::Vec2 wind_m_s) const noexcept;

  // Precomputes a fixed-size 2D canopy shelter plane for the prevailing wind so
  // camera ring updates refill the meadow grid in O(1) bilinear lookups with zero
  // raymarch or exp() stalls and zero steady-state allocations.
  [[nodiscard]] nature::Status bake_canopy(float canopy_z_m, nature::Vec2 wind_m_s) noexcept;

  // Fills a row-major Meadow shelter plane matching MeadowConfig with zero allocations
  // when out_shelter already has rows * columns elements.
  [[nodiscard]] nature::Status fill_meadow(const nature::MeadowConfig& grid, nature::Vec2 wind_m_s,
                                           std::vector<float>& out_shelter) const noexcept;

  [[nodiscard]] bool valid() const noexcept {
    return !voxels_.empty();
  }

private:
  [[nodiscard]] float sample_voxel(float wx, float wy, float wz) const noexcept;
  [[nodiscard]] float sample_surface_z(float wx, float wy) const noexcept;
  [[nodiscard]] float sample_canopy(float wx, float wy) const noexcept;

  world::Vec3 origin_m_{};
  world::Vec3 span_m_{64.0F, 64.0F, 16.0F};
  std::vector<std::uint8_t> voxels_;
  std::vector<float> surface_z_;
  std::vector<float> canopy_shelter_;
  nature::Vec2 baked_wind_{};
  float baked_canopy_z_{-1.0F};
};

} // namespace wind::placement
