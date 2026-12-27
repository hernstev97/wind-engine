#include "domain.hpp"

#include <algorithm>
#include <array>
#include <wind/nature/surface_loads.hpp>

namespace wind::nature {

Result<ContactLoad> SurfaceLoads::contact(double mass_kg, double area_m2, double impulse_ns,
                                          double stop_s) noexcept {
  using detail::within;
  if (!within(mass_kg, 0.0, 1.0e9) || !within(area_m2, 1.0e-9, 1.0e8) ||
      !within(impulse_ns, 0.0, 1.0e9) || !within(stop_s, 1.0e-6, 1.0e6)) {
    return {{}, {Error::invalid_input, "Invalid mass, area, impulse or stopping time"}};
  }
  const double force = mass_kg * gravity_m_s2 + impulse_ns / stop_s;
  return {{force, force / area_m2}};
}

Result<BeamResponse> SurfaceLoads::evaluate(Beam beam, BeamLoads loads) noexcept {
  using detail::within;
  const auto [length, width, thickness, young] = beam;
  if (!within(length, 0.01, 1.0e3) || !within(width, 0.001, 1.0e3) ||
      !within(thickness, 0.001, 1.0e3) || !within(young, 1.0, 1.0e13) ||
      !within(loads.pressure_pa, 0.0, 1.0e12)) {
    return {{}, {Error::invalid_input, "Invalid beam geometry, modulus or pressure"}};
  }
  if (loads.points.size() > max_points) {
    return {{}, {Error::capacity, "Too many point loads on one beam"}};
  }
  std::array<PointLoad, max_points> storage{};
  auto points = std::span(storage).first(loads.points.size());
  for (std::size_t i = 0; i < points.size(); ++i) {
    const auto point = loads.points[i];
    if (!within(point.position_m, 0.0, length) || !within(point.force_n, 0.0, 1.0e12)) {
      return {{}, {Error::invalid_input, "Invalid point load or position outside supports"}};
    }
    points[i] = point;
  }
  // Canonical summation and shear jumps, independent of contact submission order.
  std::ranges::sort(points, [](PointLoad a, PointLoad b) {
    return a.position_m == b.position_m ? a.force_n < b.force_n : a.position_m < b.position_m;
  });

  const double w = loads.pressure_pa * width; // line load (N/m)
  const double inertia = width * thickness * thickness * thickness / 12.0;
  const double rigidity = young * inertia;
  const double length2 = length * length;
  BeamResponse response;
  response.left_n = response.right_n = 0.5 * w * length;
  response.midspan_deflection_m = 5.0 * w * length2 * length2 / (384.0 * rigidity);
  double shear = response.left_n;
  for (const auto& [a, force] : points) {
    const double b = length - a;
    const double left = force * b / length;
    response.left_n += left;
    response.right_n += force * a / length;
    if (a > 0.0) {
      shear += left;
    }
    const double d = std::min(a, b);
    response.midspan_deflection_m += force * d * (3.0 * length2 - 4.0 * d * d) / (48.0 * rigidity);
  }

  // With downward loads shear decreases monotonically. The maximum moment occurs
  // at its first zero (inside a uniform-load interval or across a point force).
  double peak = 0.0;
  for (const auto& [a, force] : points) {
    if (a == 0.0) {
      continue;
    }
    if (shear <= w * a) {
      break;
    }
    shear -= force;
    peak = a;
    if (shear <= w * a) {
      break;
    }
  }
  if (w > 0.0 && shear > w * peak) {
    peak = std::min(length, shear / w);
  }
  response.peak_position_m = peak;
  response.peak_moment_nm = 0.5 * w * peak * (length - peak);
  for (const auto& [a, force] : points) {
    response.peak_moment_nm += force * std::min(a, peak) * (length - std::max(a, peak)) / length;
  }
  response.peak_stress_pa = response.peak_moment_nm * (0.5 * thickness) / inertia;
  return {response};
}

} // namespace wind::nature
