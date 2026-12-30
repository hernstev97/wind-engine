#include "domain.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <new>
#include <numbers>
#include <utility>
#include <wind/nature/meadow.hpp>
#include <wind/nature/surface_loads.hpp>
#include <wind/nature/wind_field.hpp>

namespace wind::nature {
namespace {

double center(double origin, std::size_t index, double cell_m) noexcept {
  return origin + (static_cast<double>(index) + 0.5) * cell_m;
}

constexpr double natural_hz = 3.2;
constexpr double omega = 2.0 * std::numbers::pi * natural_hz;

// Exact underdamped step for a constant target. y = bend - target,
// y'' + 2 damping * omega * y' + omega^2 * y = 0.
struct Spring {
  float xx, xv, vx, vv;

  void advance(float& x, float& v, float target) const noexcept {
    const float y = x - target;
    // At float resolution the tip can stall one rounding step from its target
    // or retain a subnormal residual velocity. Use a 0.1 nm floor near zero.
    constexpr float tolerance = 4 * std::numeric_limits<float>::epsilon();
    const float resolution_m = std::max(1.0e-10F, tolerance * std::abs(target));
    if (std::abs(y) <= resolution_m && std::abs(v) <= static_cast<float>(omega) * resolution_m) {
      x = target;
      v = 0;
      return;
    }
    x = target + xx * y + xv * v;
    v = vx * y + vv * v;
  }
};

Spring blade_spring() noexcept {
  constexpr double damping = 0.81;
  constexpr double decay = omega * damping;
  const double damped = omega * std::sqrt(1.0 - damping * damping);
  const double envelope = std::exp(-decay * step_s);
  const double c = envelope * std::cos(damped * step_s);
  const double s = envelope * std::sin(damped * step_s) / damped;
  return {static_cast<float>(c + decay * s), static_cast<float>(s),
          static_cast<float>(-omega * omega * s), static_cast<float>(c - decay * s)};
}

template <class T>
void shift_plane(std::vector<T>& data, std::size_t columns, std::size_t rows, std::int64_t dx,
                 std::int64_t dy, T fill_value = T{}) noexcept {
  if (dx == 0 && dy == 0) {
    return;
  }
  const auto cols = static_cast<std::int64_t>(columns);
  const auto row_count = static_cast<std::int64_t>(rows);
  if (std::abs(dx) >= cols || std::abs(dy) >= row_count) {
    std::ranges::fill(data, fill_value);
    return;
  }
  const auto y_begin = dy >= 0 ? std::int64_t{0} : row_count - 1;
  const auto y_end = dy >= 0 ? row_count : std::int64_t{-1};
  const auto y_step = dy >= 0 ? std::int64_t{1} : std::int64_t{-1};
  const auto x_begin = dx >= 0 ? std::int64_t{0} : cols - 1;
  const auto x_end = dx >= 0 ? cols : std::int64_t{-1};
  const auto x_step = dx >= 0 ? std::int64_t{1} : std::int64_t{-1};
  for (std::int64_t y = y_begin; y != y_end; y += y_step) {
    const auto src_y = y + dy;
    const auto dst_row = static_cast<std::size_t>(y) * columns;
    if (src_y < 0 || src_y >= row_count) {
      std::fill_n(data.data() + dst_row, columns, fill_value);
      continue;
    }
    const auto src_row = static_cast<std::size_t>(src_y) * columns;
    for (std::int64_t x = x_begin; x != x_end; x += x_step) {
      const auto src_x = x + dx;
      data[dst_row + static_cast<std::size_t>(x)] =
          (src_x >= 0 && src_x < cols) ? data[src_row + static_cast<std::size_t>(src_x)]
                                       : fill_value;
    }
  }
}

} // namespace

Status Meadow::reset(MeadowConfig config) noexcept {
  using detail::within;
  if (config.columns == 0 || config.rows == 0 || config.rows > max_cells / config.columns) {
    return {Error::capacity, "Invalid meadow grid dimensions"};
  }
  if (!config.valid_mapping() || !within(config.drag_area_m2, 1.0e-8, 1.0) ||
      !within(config.stiffness_n_per_m, 1.0e-6, 1.0e6) ||
      !within(config.half_depth_pa, 1.0, 1.0e9) ||
      !within(config.recovery_half_life_s, 1.0, 600.0) ||
      !detail::bounded(Vec2{center(config.origin_m.x, config.columns - 1, config.cell_m),
                            center(config.origin_m.y, config.rows - 1, config.cell_m)})) {
    return {Error::invalid_input, "Invalid meadow position, blade or recovery parameters"};
  }
  Meadow next;
  next.grid_ = config;
  const auto count = config.rows * config.columns;
  try {
    next.bend_x_.resize(count);
    next.bend_y_.resize(count);
    next.speed_x_.resize(count);
    next.speed_y_.resize(count);
    next.depth_.resize(count);
    next.lay_x_.resize(count);
    next.lay_y_.resize(count);
    next.shelter_.assign(count, 1.0F);
    next.wind_row_.resize(config.columns);
  } catch (const std::bad_alloc&) {
    return {Error::initialization, "Meadow storage unavailable"};
  }
  if (config.accumulate_tracks) {
    if (auto result = next.history_.reset(config); !result) {
      return result;
    }
  }
  *this = std::move(next);
  return {};
}

Status Meadow::set_shelter(std::span<const float> factors) noexcept {
  if (depth_.empty()) {
    return {Error::initialization, "Reset the meadow before setting shelter"};
  }
  if (factors.empty()) {
    std::ranges::fill(shelter_, 1.0F);
    has_shelter_ = false;
    return {};
  }
  if (factors.size() != shelter_.size()) {
    return {Error::invalid_input, "Shelter grid size does not match meadow"};
  }
  for (const float factor : factors) {
    if (!std::isfinite(factor) || factor < 0.0F || factor > 1.0F) {
      return {Error::invalid_input, "Shelter factor must be finite and in [0, 1]"};
    }
  }
  std::ranges::copy(factors, shelter_.begin());
  has_shelter_ = true;
  return {};
}

Status Meadow::shift_origin(std::int64_t dx_cells, std::int64_t dy_cells) noexcept {
  if (depth_.empty()) {
    return {Error::initialization, "Reset the meadow before shifting"};
  }
  if (dx_cells == 0 && dy_cells == 0) {
    return {};
  }
  auto next_grid = grid_;
  next_grid.origin_m.x += static_cast<double>(dx_cells) * grid_.cell_m;
  next_grid.origin_m.y += static_cast<double>(dy_cells) * grid_.cell_m;
  if (!next_grid.valid_mapping() ||
      !detail::bounded(Vec2{center(next_grid.origin_m.x, next_grid.columns - 1, next_grid.cell_m),
                            center(next_grid.origin_m.y, next_grid.rows - 1, next_grid.cell_m)})) {
    return {Error::invalid_input, "Shifted meadow origin out of bounds"};
  }
  shift_plane(bend_x_, grid_.columns, grid_.rows, dx_cells, dy_cells);
  shift_plane(bend_y_, grid_.columns, grid_.rows, dx_cells, dy_cells);
  shift_plane(speed_x_, grid_.columns, grid_.rows, dx_cells, dy_cells);
  shift_plane(speed_y_, grid_.columns, grid_.rows, dx_cells, dy_cells);
  shift_plane(depth_, grid_.columns, grid_.rows, dx_cells, dy_cells);
  shift_plane(lay_x_, grid_.columns, grid_.rows, dx_cells, dy_cells);
  shift_plane(lay_y_, grid_.columns, grid_.rows, dx_cells, dy_cells);
  if (has_shelter_) {
    shift_plane(shelter_, grid_.columns, grid_.rows, dx_cells, dy_cells, 1.0F);
  }
  grid_ = next_grid;
  if (grid_.accumulate_tracks) {
    history_.shift_origin(dx_cells, dy_cells);
  }
  return {};
}

MeadowView Meadow::read() const noexcept {
  if (depth_.empty()) {
    return {};
  }
  const auto& depth = grid_.accumulate_tracks ? history_.depth_ : depth_;
  return {grid_, tick_, bend_x_, bend_y_, speed_x_, speed_y_, depth, lay_x_, lay_y_};
}

Status Meadow::step(const WindField& wind, std::span<const Track> tracks) noexcept {
  if (depth_.empty()) {
    return {Error::initialization, "Reset the meadow before stepping"};
  }
  if (tracks.size() > max_tracks) {
    return {Error::capacity, "Too many tracks in a tick"};
  }
  std::array<double, max_tracks> pressures{};
  for (std::size_t i = 0; i < tracks.size(); ++i) {
    const auto& t = tracks[i];
    if (!detail::bounded(t.start_m) || !detail::bounded(t.end_m) ||
        !detail::within(t.radius_m, 0.001, 100.0)) {
      return {Error::invalid_input, "Invalid contact path or radius"};
    }
    const double area = std::numbers::pi * t.radius_m * t.radius_m;
    const auto load = SurfaceLoads::contact(t.mass_kg, area, t.impulse_ns, t.stop_s);
    if (!load) {
      return load.status;
    }
    pressures[i] = load.value.pressure_pa;
  }

  const double recovery = std::exp2(-step_s * bio_time_scale / grid_.recovery_half_life_s);
  for (std::size_t i = 0; i < depth_.size(); ++i) {
    if (depth_[i] > 0.0F) {
      depth_[i] = static_cast<float>(depth_[i] * recovery);
      if (depth_[i] < 1.0e-6F) { // less than a micrometre of imprint
        depth_[i] = lay_x_[i] = lay_y_[i] = 0;
      }
    }
  }
  for (std::size_t i = 0; i < tracks.size(); ++i) {
    press(tracks[i], pressures[i]);
  }
  if (grid_.accumulate_tracks) {
    // Only the raw pressure peak drives re-entry. Keep recovery and the
    // direction of the last real load independent of the cumulative depth.
    history_.advance(depth_);
  }
  bend(wind);
  ++tick_;
  return {};
}

void Meadow::press(const Track& track, double pressure_pa) noexcept {
  const auto start = track.start_m;
  const auto end = track.end_m;
  const auto radius = track.radius_m;
  const Vec2 path{end.x - start.x, end.y - start.y};
  const double length2 = path.x * path.x + path.y * path.y;
  const double inverse_length = length2 > 0.0 ? 1.0 / std::sqrt(length2) : 0.0;
  // Clip before conversion, including sweeps entirely outside this field.
  const auto index = [&](double position, double origin, std::size_t count) {
    const double cell = std::floor((position - origin) / grid_.cell_m);
    return static_cast<std::size_t>(std::clamp(cell, 0.0, static_cast<double>(count - 1)));
  };
  const auto x0 = index(std::min(start.x, end.x) - radius, grid_.origin_m.x, grid_.columns);
  const auto x1 = index(std::max(start.x, end.x) + radius, grid_.origin_m.x, grid_.columns);
  const auto y0 = index(std::min(start.y, end.y) - radius, grid_.origin_m.y, grid_.rows);
  const auto y1 = index(std::max(start.y, end.y) + radius, grid_.origin_m.y, grid_.rows);
  for (std::size_t y = y0; y <= y1; ++y) {
    const double dy = center(grid_.origin_m.y, y, grid_.cell_m) - start.y;
    for (std::size_t x = x0; x <= x1; ++x) {
      const double dx = center(grid_.origin_m.x, x, grid_.cell_m) - start.x;
      const double along =
          length2 > 0.0 ? std::clamp((dx * path.x + dy * path.y) / length2, 0.0, 1.0) : 0.0;
      const double rx = dx - path.x * along;
      const double ry = dy - path.y * along;
      const double r2 = (rx * rx + ry * ry) / (radius * radius);
      if (r2 >= 1.0) {
        continue;
      }
      // The instantaneous parabolic disk integrates to force. Store the peak of the sweep.
      const double local_pa = 2.0 * pressure_pa * (1.0 - r2);
      const auto depth =
          static_cast<float>(grid_.height_m * local_pa / (grid_.half_depth_pa + local_pa));
      const auto i = y * grid_.columns + x;
      if (depth > depth_[i]) {
        depth_[i] = depth;
        lay_x_[i] = static_cast<float>(path.x * inverse_length);
        lay_y_[i] = static_cast<float>(path.y * inverse_length);
      }
    }
  }
}

void Meadow::bend(const WindField& wind) noexcept {
  constexpr double air_density_kg_m3 = 1.225;
  const auto spring = blade_spring();
  const auto& depression = grid_.accumulate_tracks ? history_.depth_ : depth_;
  const double gain = 0.5 * air_density_kg_m3 * grid_.drag_area_m2 / grid_.stiffness_n_per_m;
  const double first_x = center(grid_.origin_m.x, 0, grid_.cell_m);
  for (std::size_t y = 0; y < grid_.rows; ++y) {
    const double row_y = center(grid_.origin_m.y, y, grid_.cell_m);
    wind.row({first_x, row_y, grid_.height_m}, grid_.cell_m, wind_row_);
    for (std::size_t x = 0; x < grid_.columns; ++x) {
      const auto i = y * grid_.columns + x;
      auto flow = wind_row_[x];
      if (has_shelter_) {
        const double factor = static_cast<double>(shelter_[i]);
        flow.x *= factor;
        flow.y *= factor;
      }
      const double speed = std::sqrt(flow.x * flow.x + flow.y * flow.y);
      // Horizontal drag / stiffness, limited to 85% of the remaining standing height.
      const double limit = 0.85 * std::max(0.0, grid_.height_m - depression[i]);
      const double scale = gain * speed * speed > limit ? limit / speed : gain * speed;
      spring.advance(bend_x_[i], speed_x_[i], static_cast<float>(flow.x * scale));
      spring.advance(bend_y_[i], speed_y_[i], static_cast<float>(flow.y * scale));
    }
  }
}

} // namespace wind::nature
