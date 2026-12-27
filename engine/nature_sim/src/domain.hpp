#pragma once

#include <cmath>
#include <wind/nature/types.hpp>

namespace wind::nature::detail {

// Bounds on local SI inputs keep intermediate distances and float conversions finite.
constexpr bool within(double value, double minimum, double maximum) noexcept {
  return value >= minimum && value <= maximum;
}

inline bool bounded(Vec2 v, double limit = 1.0e6) noexcept {
  return std::abs(v.x) <= limit && std::abs(v.y) <= limit;
}

inline bool bounded(Vec3 v, double limit = 1.0e6) noexcept {
  return bounded(Vec2{v.x, v.y}, limit) && std::abs(v.z) <= limit;
}

} // namespace wind::nature::detail
