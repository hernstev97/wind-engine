#pragma once

#include <cstddef>
#include <cstdint>

namespace wind::placement {

struct GrassScatter {
  std::uint32_t strata_per_axis{336}, seed{1};
  float min_normal_z{0.75F};
  float shore_clearance_m{0.05F}; // vertical distance above each lake plane, inside its disk
  std::uint32_t path_margin_mm{150};
  float height_m{0.30F}; // before field attachment and outside its footprint
};

struct GrassRingFade {
  float start_m{};
  float end_m{};
  bool operator==(const GrassRingFade&) const = default;
};

struct MeadowRingConfig {
  float tile_size_m{8.0F};
  std::uint32_t tiles_per_axis{8};
  std::uint32_t strata_per_tile{42};
  float hysteresis_m{1.0F};
  float fade_start_m{20.0F};
  float fade_end_m{25.0F};
  GrassScatter scatter{};

  [[nodiscard]] float min_edge_distance_m() const noexcept {
    return 0.5F * static_cast<float>(tiles_per_axis > 0 ? tiles_per_axis - 1U : 0U) * tile_size_m -
           hysteresis_m;
  }

  [[nodiscard]] std::size_t max_instances() const noexcept {
    const auto tile_slots = static_cast<std::size_t>(strata_per_tile) * strata_per_tile;
    return static_cast<std::size_t>(tiles_per_axis) * tiles_per_axis * tile_slots;
  }
};

struct MeadowRingStats {
  std::int32_t origin_tx{}, origin_ty{};
  std::uint32_t tiles_per_axis{};
  std::uint32_t max_instances{};
  std::uint32_t active_instances{};
  std::uint64_t tiles_built{};
  std::uint64_t tiles_reused{};
  std::uint64_t ring_shifts{};
  std::size_t fixed_cpu_bytes{};
  std::size_t fixed_gpu_instance_bytes{};
};

} // namespace wind::placement
