#include "scan.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace wind::assets {
namespace {
using world::Vec3;
float dot(Vec3 a, Vec3 b) noexcept {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}
} // namespace

float RockProxy::distance(Vec3 point) const noexcept {
  float result = std::numeric_limits<float>::lowest();
  for (const auto& plane : planes) {
    result = std::max(result, dot(plane.normal, point) - plane.offset);
  }
  return result;
}

RockProxy make_proxy(const Scan& scan) noexcept {
  RockProxy proxy{};
  proxy.low = scan.low;
  proxy.high = scan.high;
  const auto a = scan.low, b = scan.high;
  const Vec3 center{(a.x + b.x) * .5F, (a.y + b.y) * .5F, (a.z + b.z) * .5F};
  proxy.center = center;
  float r2 = 0;
  for (const auto& corner : scan.corners) {
    const auto p = corner.position;
    const Vec3 delta{p.x - center.x, p.y - center.y, p.z - center.z};
    r2 = std::max(r2, dot(delta, delta));
  }
  proxy.radius = std::sqrt(r2);
  // Cubemap lattice, shared edges counted once: 5^3 - 3^3 directions.
  std::size_t index = 0;
  for (int x = -2; x <= 2; ++x) {
    for (int y = -2; y <= 2; ++y) {
      for (int z = -2; z <= 2; ++z) {
        if (std::max({std::abs(x), std::abs(y), std::abs(z)}) != 2) {
          continue;
        }
        const float length = std::sqrt(static_cast<float>(x * x + y * y + z * z));
        const Vec3 n{static_cast<float>(x) / length, static_cast<float>(y) / length,
                     static_cast<float>(z) / length};
        float support = std::numeric_limits<float>::lowest();
        for (const auto& corner : scan.corners) {
          support = std::max(support, dot(n, corner.position));
        }
        proxy.planes[index++] = {n, support};
      }
    }
  }
  return proxy;
}
} // namespace wind::assets
