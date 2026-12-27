#pragma once

#include <cstdint>
#include <span>
#include <wind/world/terrain.hpp>

namespace wind::world {
struct Snapshot;
}

namespace wind::placement {

enum class PlacementCode : std::uint8_t {
  OK,
  TOO_STEEP,
  UNDERWATER,
  OVERLAP,
  OUT_OF_BOUNDS,
  NO_CROSSING,
  INVALID_BANKS,
  CAPACITY,
  INVALID_INPUT
};

struct PlacementRules {
  double max_slope_deg{45.0};
  std::int32_t min_spacing_mm{};
  bool dry_only{true};
  float max_drop_m{128.0F};
};

struct [[nodiscard]] PlacementResult {
  PlacementCode code{PlacementCode::INVALID_INPUT};
  world::Hit anchor{};
  [[nodiscard]] explicit operator bool() const noexcept {
    return code == PlacementCode::OK;
  }
};

struct PropPlacer {
  // Cast from the supplied height, including inside caves. The prefab pivot is the foot.
  // Minimum separation is Euclidean in 3D, against saved pivots and this batch's accepted hits.
  [[nodiscard]] static PlacementResult place(const world::Snapshot& scene, world::Vec3 origin_m,
                                             PlacementRules rules = {},
                                             std::span<const world::Hit> occupied = {}) noexcept;
};

} // namespace wind::placement
