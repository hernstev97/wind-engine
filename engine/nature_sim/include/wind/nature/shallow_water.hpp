#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include <wind/nature/types.hpp>

namespace wind::nature {

struct Spring {
  Vec2 position_m{};
  double radius_m{}, inflow_m3_s{};
};

struct WaterGrid {
  std::size_t columns{}, rows{};
  Vec2 origin_m{};
  double cell_m{0.5};
  double manning_s_m13{0.035}; // s / m^(1/3)
  double drag_per_s{0.7}, evaporation_m_s{};
  double waterfall_drop_m{0.75}, waterfall_min_m3_s{1e-5};
  bool open_west{}, open_east{}, open_south{}, open_north{};
  // Optional conservative numerical diffusion for steep, resolved bores.
  bool damp_wave_fronts{};
};

struct WaterfallEmitter {
  Vec3 lip_m{};
  Vec2 edge_tangent{}, launch_m_s{};
  double discharge_m3_s{}, flight_s{};
  Vec3 impact_m{}; // horizontal jet projected onto the receiving surface plane
};

struct WaterTick {
  std::uint64_t tick{};
  std::size_t substeps{};
  double max_courant{}, added_m3{}, escaped_m3{}, evaporated_m3{};
};

// Row major, +X fastest. Signed outward flux at each face, negative for inflow.
// Fluxes, velocities and jets sample the last transport substep, depth is post-step.
struct WaterView {
  WaterGrid grid{};
  WaterTick stats{};
  std::span<const double> depth_m, vx_m_s, vy_m_s, turbulence;
  std::span<const double> west_m3_s, east_m3_s, south_m3_s, north_m3_s;
  std::span<const WaterfallEmitter> waterfalls;
};

class ShallowWater {
public:
  static constexpr std::size_t max_cells = 262144;
  static constexpr double mobile_depth_m = 1e-7;

  ShallowWater() = default;
  ShallowWater(const ShallowWater&) = delete;
  ShallowWater& operator=(const ShallowWater&) = delete;
  ShallowWater(ShallowWater&&) noexcept = default;
  ShallowWater& operator=(ShallowWater&&) noexcept = default;

  // Copy local hydraulic bed samples (including solid obstacles) and fixed sources.
  // Empty initial depth starts dry. Failure preserves the previous simulation.
  [[nodiscard]] Status reset(WaterGrid grid, std::span<const double> bed_m,
                             std::span<const double> depth_m = {},
                             std::span<const Spring> springs = {}) noexcept;
  [[nodiscard]] Status step() noexcept;
  [[nodiscard]] WaterView read() const noexcept;

private:
  enum Face : std::uint8_t { west, east, south, north };
  [[nodiscard]] Status add_source(Spring spring) noexcept;
  void transport(double dt) noexcept;
  void emit(std::size_t i, Vec2 direction, double speed, double flow, double level) noexcept;
  void integrate(double dt) noexcept;

  WaterGrid grid_{};
  WaterTick stats_{};
  double max_depth_{}, max_speed_{};
  std::vector<double> bed_, depth_, supply_, vx_, vy_, foam_;
  std::array<std::vector<double>, 4> speed_, flux_;
  std::vector<WaterfallEmitter> jets_;
};

} // namespace wind::nature
