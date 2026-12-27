#pragma once

#include <algorithm>
#include <cmath>
#include <wind/placement/path_spline.hpp>

namespace wind::placement::detail {

// Double precision until projection onto the immutable world geometry.
struct Point {
  double x{}, y{}, z{};
  [[nodiscard]] world::Vec3 narrow() const noexcept {
    return {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
  }
};

inline Point wide(world::Vec3 p) noexcept {
  return {p.x, p.y, p.z};
}

inline Point operator+(Point a, Point b) noexcept {
  return {a.x + b.x, a.y + b.y, a.z + b.z};
}

inline Point operator-(Point a, Point b) noexcept {
  return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline Point operator*(Point a, double s) noexcept {
  return {a.x * s, a.y * s, a.z * s};
}

inline double dot_xy(Point a, Point b) noexcept {
  return a.x * b.x + a.y * b.y;
}

inline double length_xy(Point v) noexcept {
  return std::sqrt(dot_xy(v, v));
}

inline double segment_distance_sq(Point a, Point b, Point p) noexcept {
  const Point d = b - a;
  const double n = dot_xy(d, d);
  const double t = n > 0 ? std::clamp(dot_xy(p - a, d) / n, 0.0, 1.0) : 0;
  const auto delta = (p - a) - d * t;
  return dot_xy(delta, delta);
}

} // namespace wind::placement::detail
