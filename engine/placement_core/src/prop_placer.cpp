#include "surface.hpp"

#include <numbers>
#include <wind/placement/prop_placer.hpp>

namespace wind::placement {

PlacementResult PropPlacer::place(const world::Snapshot& scene, world::Vec3 origin_m,
                                  PlacementRules rules,
                                  std::span<const world::Hit> occupied) noexcept {
  if (!detail::finite(origin_m) || !(rules.max_slope_deg >= 0 && rules.max_slope_deg <= 90) ||
      rules.min_spacing_mm < 0 || !std::isfinite(rules.max_drop_m) || rules.max_drop_m < 0 ||
      (rules.dry_only && !detail::valid_lakes(scene))) {
    return {PlacementCode::INVALID_INPUT};
  }
  const auto hit = scene.surface_below(origin_m, rules.max_drop_m);
  if (!hit || !detail::finite(hit->position) || !detail::finite(hit->normal)) {
    return {PlacementCode::OUT_OF_BOUNDS};
  }
  const auto n = hit->normal;
  const double slope = std::atan2(std::hypot(static_cast<double>(n.x), n.y), n.z);
  if (n.z <= 0 || slope > rules.max_slope_deg * (std::numbers::pi / 180.0)) {
    return {PlacementCode::TOO_STEEP, *hit};
  }
  if (rules.dry_only && detail::underwater(scene, hit->position)) {
    return {PlacementCode::UNDERWATER, *hit};
  }

  const double min_m = rules.min_spacing_mm / 1000.0;
  const auto overlaps = [p = hit->position, min_m](const auto& other) {
    const double x = static_cast<double>(p.x) - other.position.x;
    const double y = static_cast<double>(p.y) - other.position.y;
    const double z = static_cast<double>(p.z) - other.position.z;
    return x * x + y * y + z * z < min_m * min_m;
  };
  if (min_m > 0) {
    const auto invalid = [](const auto& other) { return !detail::finite(other.position); };
    if (std::ranges::any_of(occupied, invalid) || std::ranges::any_of(scene.placements, invalid)) {
      return {PlacementCode::INVALID_INPUT};
    }
    if (std::ranges::any_of(occupied, overlaps) ||
        std::ranges::any_of(scene.placements, overlaps)) {
      return {PlacementCode::OVERLAP, *hit};
    }
  }
  return {PlacementCode::OK, *hit};
}

} // namespace wind::placement
