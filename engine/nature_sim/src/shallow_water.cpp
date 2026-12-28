#include "domain.hpp"

#include <algorithm>
#include <cmath>
#include <new>
#include <utility>
#include <wind/nature/shallow_water.hpp>

namespace wind::nature {
namespace {

bool rate(double value, double maximum) noexcept {
  return value == 0 || detail::within(value, 1e-12, maximum);
}

double clean(double value) noexcept {
  return std::abs(value) < 1e-100 ? 0 : value;
}

} // namespace

Status ShallowWater::reset(WaterGrid grid, std::span<const double> bed_m,
                           std::span<const double> depth_m,
                           std::span<const Spring> springs) noexcept {
  if (!grid.columns || !grid.rows || grid.rows > max_cells / grid.columns || springs.size() > 64) {
    return {Error::capacity, "Invalid water grid or source count"};
  }
  const auto count = grid.columns * grid.rows;
  if (bed_m.size() != count || (!depth_m.empty() && depth_m.size() != count) ||
      !detail::bounded(grid.origin_m) || !detail::within(grid.cell_m, 0.1, 100) ||
      !rate(grid.manning_s_m13, 1) || !rate(grid.drag_per_s, 100) ||
      !rate(grid.evaporation_m_s, 1) || !detail::within(grid.waterfall_drop_m, 0.01, 1e5) ||
      !detail::within(grid.waterfall_min_m3_s, 1e-12, 1e6)) {
    return {Error::invalid_input, "Invalid hydraulic input"};
  }

  ShallowWater next;
  grid.origin_m = {clean(grid.origin_m.x), clean(grid.origin_m.y)};
  next.grid_ = grid;
  try {
    next.bed_.resize(count);
    next.depth_.resize(count);
    next.supply_.resize(count);
    next.vx_.resize(count);
    next.vy_.resize(count);
    next.foam_.resize(count);
    for (auto& channel : next.speed_) {
      channel.resize(count);
    }
    for (auto& channel : next.flux_) {
      channel.resize(count);
    }
    // At most one jet per internal face, including a checkerboard of cliffs.
    next.jets_.reserve(2 * count - grid.columns - grid.rows);
  } catch (const std::bad_alloc&) {
    return {Error::initialization, "Water storage unavailable"};
  }
  for (std::size_t i = 0; i < count; ++i) {
    const double depth = depth_m.empty() ? 0 : depth_m[i];
    if (!detail::within(bed_m[i], -1e5, 1e5) || !detail::within(depth, 0, 100)) {
      return {Error::invalid_input, "Invalid bed or water depth"};
    }
    next.bed_[i] = clean(bed_m[i]);
    next.depth_[i] = clean(depth);
    next.max_depth_ = std::max(next.max_depth_, next.depth_[i]);
  }
  for (auto spring : springs) {
    if (auto status = next.add_source(spring); !status) {
      return status;
    }
  }
  *this = std::move(next);
  return {};
}

Status ShallowWater::add_source(Spring spring) noexcept {
  if (!detail::bounded(spring.position_m, 1e8) || !detail::within(spring.radius_m, 0.001, 1e5) ||
      !detail::within(spring.inflow_m3_s, 1e-8, 1e4)) {
    return {Error::invalid_input, "Invalid spring"};
  }
  const double dx = grid_.cell_m;
  const auto inside = [&](std::size_t i) {
    const auto row = i / grid_.columns;
    const double x = grid_.origin_m.x + (static_cast<double>(i % grid_.columns) + 0.5) * dx -
                     spring.position_m.x;
    const double y = grid_.origin_m.y + (static_cast<double>(row) + 0.5) * dx - spring.position_m.y;
    return x * x + y * y <= spring.radius_m * spring.radius_m;
  };
  std::size_t cells = 0;
  for (std::size_t i = 0; i < supply_.size(); ++i) {
    if (inside(i)) {
      ++cells;
    }
  }
  if (!cells) {
    return {Error::invalid_input, "Spring must cover a cell centre"};
  }
  const double rise = spring.inflow_m3_s * step_s / (dx * dx * static_cast<double>(cells));
  for (std::size_t i = 0; i < supply_.size(); ++i) {
    if (inside(i)) {
      supply_[i] += rise;
      if (supply_[i] > 1) {
        return {Error::capacity, "Spring rise exceeds one metre per tick"};
      }
    }
  }
  return {};
}

Status ShallowWater::step() noexcept {
  if (depth_.empty() || max_depth_ > 1000) {
    return {Error::capacity, "Water grid missing or depth exceeds operating range"};
  }
  stats_ = {stats_.tick + 1};
  const double dx = grid_.cell_m;
  const double area = dx * dx;
  max_depth_ = 0;
  for (std::size_t i = 0; i < depth_.size(); ++i) {
    const double h = depth_[i] + supply_[i];
    const double loss = std::min(h, grid_.evaporation_m_s * step_s);
    depth_[i] = clean(h - loss);
    stats_.added_m3 += supply_[i] * area;
    stats_.evaporated_m3 += loss * area;
    max_depth_ = std::max(max_depth_, depth_[i]);
  }
  double remaining = step_s;
  while (remaining > 0) {
    // Reconstructed pressure head <= H. Thus |delta u| <= g H dt/dx <= 0.24 c.
    // Including that acceleration keeps (|u_new| + c) dt/dx <= 0.24 per axis.
    // Even four outgoing faces cannot withdraw more than 96% of a donor.
    const double wave = std::sqrt(gravity_m_s2 * max_depth_);
    const double bound = std::max(max_speed_, wave) + 1.25 * wave;
    const double dt = bound > 0 ? std::min(remaining, 0.24 * dx / bound) : remaining;
    transport(dt);
    stats_.max_courant = std::max(stats_.max_courant, (max_speed_ + wave) * dt / dx);
    integrate(dt);
    ++stats_.substeps;
    remaining -= dt;
  }
  return {};
}

void ShallowWater::transport(double dt) noexcept {
  max_speed_ = 0;
  jets_.clear();
  const double dx = grid_.cell_m;
  const double acceleration = gravity_m_s2 * dt / dx;
  const double friction = gravity_m_s2 * dt * grid_.manning_s_m13 * grid_.manning_s_m13;
  const double drag = 1 + dt * grid_.drag_per_s;

  // One inertial pipe per face. Only water above the higher sill can cross.
  // The receiving column below a dry lip cannot pull the jet down the cliff.
  const auto pipe = [&](std::size_t i, std::size_t j, Face out, Face back, Vec2 normal) {
    const double dz = bed_[i] - bed_[j];
    const double a = std::max(0.0, depth_[i] + std::min(0.0, dz));
    const double b = std::max(0.0, depth_[j] - std::max(0.0, dz));
    const double trial = speed_[out][i] + acceleration * (a - b);
    const double h = trial > 0 ? a : b;
    double u = 0;
    if (h >= mobile_depth_m && std::abs(trial) >= 1e-10) {
      // Semi-implicit Manning drag for a wide channel, hydraulic radius ~ depth.
      u = clean(trial / (drag + friction * std::abs(trial) / (h * std::cbrt(h))));
    }
    double q = dx * h * u;
    if (grid_.damp_wave_fronts && std::min(a, b) >= mobile_depth_m) {
      // Diffuse the reconstructed free-surface jump across a shared wet
      // face. Equal levels and dry sills have zero correction. The donor
      // loses at most another 0.5*c*h, inside the existing |u|+c bound.
      const double c = std::sqrt(gravity_m_s2 * std::max(a, b));
      q += .5 * dx * c * (a - b);
    }
    speed_[out][i] = u;
    speed_[back][j] = -u;
    flux_[out][i] = q;
    flux_[back][j] = -q;
    max_speed_ = std::max(max_speed_, std::abs(u));
    if (std::abs(dz) >= grid_.waterfall_drop_m && std::abs(q) >= grid_.waterfall_min_m3_s) {
      if (q > 0 && dz - depth_[j] >= grid_.waterfall_drop_m) {
        emit(i, normal, u, q, bed_[j] + depth_[j]);
      } else if (q < 0 && -dz - depth_[i] >= grid_.waterfall_drop_m) {
        emit(j, {-normal.x, -normal.y}, -u, -q, bed_[i] + depth_[i]);
      }
    }
  };
  const auto drain = [&](std::size_t i, Face face) {
    const double h = depth_[i];
    const double u = h >= mobile_depth_m ? std::sqrt(gravity_m_s2 * h) : 0;
    speed_[face][i] = u;
    flux_[face][i] = dx * h * u;
    max_speed_ = std::max(max_speed_, u);
    stats_.escaped_m3 += flux_[face][i] * dt;
  };
  const auto width = grid_.columns;
  for (std::size_t y = 0; y < grid_.rows; ++y) {
    const auto row = y * width;
    if (grid_.open_west) {
      drain(row, west);
    }
    if (grid_.open_east) {
      drain(row + width - 1, east);
    }
    for (std::size_t x = 0; x < width; ++x) {
      const auto i = row + x;
      if (x + 1 < width) {
        pipe(i, i + 1, east, west, {1, 0});
      }
      if (y + 1 < grid_.rows) {
        pipe(i, i + width, north, south, {0, 1});
      }
    }
  }
  for (std::size_t x = 0; x < width; ++x) {
    if (grid_.open_south) {
      drain(x, south);
    }
    if (grid_.open_north) {
      drain(depth_.size() - width + x, north);
    }
  }
}

void ShallowWater::emit(std::size_t i, Vec2 direction, double speed, double flow,
                        double level) noexcept {
  const auto row = i / grid_.columns;
  const double x = static_cast<double>(i % grid_.columns) + 0.5 + 0.5 * direction.x;
  const double y = static_cast<double>(row) + 0.5 + 0.5 * direction.y;
  const Vec3 lip{grid_.origin_m.x + x * grid_.cell_m, grid_.origin_m.y + y * grid_.cell_m,
                 bed_[i] + depth_[i]};
  const Vec2 launch{speed * direction.x, speed * direction.y};
  const double t = std::sqrt(2 * (lip.z - level) / gravity_m_s2);
  jets_.push_back({lip,
                   {-direction.y, direction.x},
                   launch,
                   flow,
                   t,
                   {lip.x + launch.x * t, lip.y + launch.y * t, level}});
}

void ShallowWater::integrate(double dt) noexcept {
  const double scale = dt / (grid_.cell_m * grid_.cell_m);
  max_depth_ = 0;
  for (std::size_t i = 0; i < depth_.size(); ++i) {
    const double net = (flux_[east][i] + flux_[west][i]) + (flux_[north][i] + flux_[south][i]);
    const double h = depth_[i];
    depth_[i] = h - scale * net;
    max_depth_ = std::max(max_depth_, depth_[i]);
    vx_[i] = 0.5 * (speed_[east][i] - speed_[west][i]);
    vy_[i] = 0.5 * (speed_[north][i] - speed_[south][i]);
    // Dimensionless surface strain proxy. Opposing streams and abrupt stops
    // give a stronger signal than uniform translation at the same speed.
    const double strain =
        std::abs(speed_[east][i] + speed_[west][i]) + std::abs(speed_[north][i] + speed_[south][i]);
    foam_[i] = std::min(1.0, strain / std::sqrt(gravity_m_s2 * std::max(h, mobile_depth_m)));
  }
}

WaterView ShallowWater::read() const noexcept {
  return {grid_,       stats_,      depth_,       vx_,          vy_,  foam_,
          flux_[west], flux_[east], flux_[south], flux_[north], jets_};
}

} // namespace wind::nature
