#pragma once

#include <cstddef>
#include <span>
#include <wind/nature/types.hpp>

namespace wind::nature {

struct ContactLoad {
  double force_n{}, pressure_pa{};
};

struct Beam {
  double span_m{2.0}, width_m{0.20}, thickness_m{0.04}, young_pa{10.0e9};
};

struct PointLoad {
  double position_m{}; // distance from left support
  double force_n{};    // downward
};

struct BeamLoads {
  double pressure_pa{}; // uniform over the entire top face
  std::span<const PointLoad> points{};
};

struct BeamResponse {
  double left_n{}, right_n{}; // positive upwards
  double peak_moment_nm{}, peak_position_m{}, peak_stress_pa{};
  double midspan_deflection_m{}; // positive downwards
};

struct SurfaceLoads {
  static constexpr std::size_t max_points = 16;

  // Additional downward impulse in N s, averaged over the stopping interval.
  [[nodiscard]] static Result<ContactLoad>
  contact(double mass_kg, double area_m2, double impulse_ns = 0.0, double stop_s = step_s) noexcept;

  // Simply supported rectangular beam. Superpose pressure and unsorted point forces.
  [[nodiscard]] static Result<BeamResponse> evaluate(Beam beam, BeamLoads loads) noexcept;
};

} // namespace wind::nature
