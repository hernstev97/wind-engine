#pragma once

#include <algorithm>
#include <cmath>
#include <wind/world/world.hpp>

namespace wind::placement::detail {

inline bool finite(world::Vec3 p) noexcept {
  return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

inline bool valid_lakes(const world::Snapshot& scene) noexcept {
  return std::ranges::all_of(scene.lakes, [](const world::Lake& lake) {
    return finite(lake.center) && std::isfinite(lake.radius) && lake.radius > 0;
  });
}

// The submerged bed must be both inside the lake footprint and below the water plane.
inline bool underwater(const world::Snapshot& scene, world::Vec3 p) noexcept {
  return std::ranges::any_of(scene.lakes, [p](const world::Lake& lake) {
    const double x = static_cast<double>(p.x) - lake.center.x;
    const double y = static_cast<double>(p.y) - lake.center.y;
    const double r = lake.radius;
    return p.z < lake.center.z && x * x + y * y < r * r;
  });
}

} // namespace wind::placement::detail
