#include "domain.hpp"

#include <algorithm>
#include <cmath>
#include <new>
#include <numbers>
#include <utility>
#include <wind/nature/lake_wave_field.hpp>
#include <wind/nature/wind_field.hpp>

namespace wind::nature {
namespace {
constexpr double density_kg_m3 = 1000;

double clean(double value) noexcept {
  return std::abs(value) < 1e-14 ? 0 : value;
}

double face_depth(double a, double b) noexcept {
  return a > 0 && b > 0 ? 2 * a * b / (a + b) : 0;
}
} // namespace

Status LakeWaveField::reset(LakeGrid grid, std::span<const double> water_depth_m) noexcept {
  if (!grid.columns || !grid.rows || grid.rows > 262144 / grid.columns ||
      grid.splash_capacity > 65536) {
    return {Error::capacity, "Invalid lake size or splash capacity"};
  }
  const auto count = grid.columns * grid.rows;
  if (water_depth_m.size() != count || !detail::bounded(grid.origin_m, 5e5) ||
      !detail::within(grid.cell_m, 0.05, 100) ||
      static_cast<double>(std::max(grid.rows, grid.columns)) * grid.cell_m > 4e5 ||
      !detail::bounded(grid.current_m_s, 100) || !detail::within(grid.level_m, -1e5, 1e5) ||
      !detail::within(grid.damping_per_s, 0, 60) || !detail::within(grid.air_drag_per_s, 0, 60)) {
    return {Error::invalid_input, "Invalid lake parameters"};
  }
  double deepest = 0;
  for (double d : water_depth_m) {
    if (d != 0 && !detail::within(d, 1e-6, 100)) {
      return {Error::invalid_input, "Invalid lake depth"};
    }
    deepest = std::max(deepest, d);
  }

  LakeWaveField next;
  grid.origin_m = {clean(grid.origin_m.x), clean(grid.origin_m.y)};
  grid.level_m = clean(grid.level_m);
  grid.damping_per_s = clean(grid.damping_per_s);
  grid.air_drag_per_s = clean(grid.air_drag_per_s);
  next.grid_ = grid;
  next.state_ = grid.seed;
  const double courant = std::sqrt(gravity_m_s2 * deepest) * step_s / grid.cell_m;
  next.substeps_ = std::max(std::size_t{1}, static_cast<std::size_t>(std::ceil(courant / 0.65)));
  next.courant_ = courant / static_cast<double>(next.substeps_);
  try {
    next.depth_.assign(water_depth_m.begin(), water_depth_m.end());
    next.height_.resize(count);
    next.velocity_.resize(count);
    next.foam_.resize(count);
    for (auto* faces : {&next.east_, &next.north_}) {
      faces->depth.resize(count);
      faces->speed.resize(count);
    }
    next.drops_.resize(grid.splash_capacity);
  } catch (const std::bad_alloc&) {
    return {Error::initialization, "Lake storage unavailable"};
  }
  for (std::size_t i = 0; i < count; ++i) {
    if ((i + 1) % grid.columns != 0) {
      next.east_.depth[i] = face_depth(water_depth_m[i], water_depth_m[i + 1]);
    }
    if (i + grid.columns < count) {
      next.north_.depth[i] = face_depth(water_depth_m[i], water_depth_m[i + grid.columns]);
    }
  }
  *this = std::move(next);
  return {};
}

std::size_t LakeWaveField::cell(Vec2 position) const noexcept {
  const double x = (position.x - grid_.origin_m.x) / grid_.cell_m;
  const double y = (position.y - grid_.origin_m.y) / grid_.cell_m;
  if (x < 0 || y < 0 || x >= static_cast<double>(grid_.columns) ||
      y >= static_cast<double>(grid_.rows)) {
    return depth_.size();
  }
  return static_cast<std::size_t>(y) * grid_.columns + static_cast<std::size_t>(x);
}

// Apply the outward gradient of a compact pressure pulse. Opposite cell
// contributions share one face, including when a footprint clips the shore.
void LakeWaveField::kick(Vec2 position, double radius, double speed, double foam) noexcept {
  const double dx = grid_.cell_m;
  const double r = std::max(1.5, radius / dx);
  const double cx = (position.x - grid_.origin_m.x) / dx - 0.5;
  const double cy = (position.y - grid_.origin_m.y) / dx - 0.5;
  const auto low = [r](double c) { return static_cast<std::size_t>(std::max(0., c - r)); };
  const auto high = [r](double c) { return static_cast<std::size_t>(c + r + 1); };
  for (auto y = low(cy); y < std::min(grid_.rows, high(cy)); ++y) {
    for (auto x = low(cx); x < std::min(grid_.columns, high(cx)); ++x) {
      const auto i = y * grid_.columns + x;
      const double u = static_cast<double>(x) - cx;
      const double v = static_cast<double>(y) - cy;
      const double weight = 1 - (u * u + v * v) / (r * r);
      if (weight <= 0 || depth_[i] == 0) {
        continue;
      }
      const double pulse = speed * weight * weight;
      const auto push = [](Faces& faces, std::size_t j, double delta) {
        if (faces.depth[j] > 0) {
          faces.speed[j] = clean(faces.speed[j] + delta);
        }
      };
      push(east_, i, pulse);
      push(north_, i, pulse);
      if (x > 0) {
        push(east_, i - 1, -pulse);
      }
      if (y > 0) {
        push(north_, i - grid_.columns, -pulse);
      }
      foam_[i] = std::min(1., clean(foam_[i] + foam * weight));
    }
  }
}

double LakeWaveField::random_unit() noexcept {
  state_ = state_ * 1664525U + 1013904223U;
  return static_cast<double>(state_) * 0x1p-32;
}

WaterSample LakeWaveField::sample(Vec2 position) const noexcept {
  if (depth_.empty() || !detail::bounded(position)) {
    return {};
  }
  const auto i = cell(position);
  if (i == depth_.size() || depth_[i] == 0) {
    return {};
  }
  const double u = .5 * (east_.speed[i] + (i ? east_.speed[i - 1] : 0));
  const double v =
      .5 * (north_.speed[i] + (i >= grid_.columns ? north_.speed[i - grid_.columns] : 0));
  return {{grid_.current_m_s.x + u, grid_.current_m_s.y + v},
          grid_.level_m + height_[i],
          std::max(0., depth_[i] + height_[i])};
}

Result<std::size_t> LakeWaveField::add_body_contact(BodyContact c) noexcept {
  if (depth_.empty() || !detail::bounded(c.position_m) || !detail::bounded(c.travel_m_s, 100) ||
      !detail::bounded(c.reaction_ns, 1e8) || !detail::within(c.duration_s, 0, step_s + 1e-8) ||
      !detail::within(c.immersion_m, 0, 100) || !detail::within(c.entry_m_s, 0, 100) ||
      !detail::within(c.area_m2, 1e-6, 1e4) || !detail::within(c.mass_kg, 1e-6, 1e6) ||
      !detail::within(c.radius_m, 0.001, 100)) {
    return {0, {Error::invalid_input, "Invalid lake contact"}};
  }
  const double travel = std::hypot(c.travel_m_s.x, c.travel_m_s.y);
  const double steps = std::max(1., std::ceil(travel * c.duration_s / grid_.cell_m));
  const double swept = std::min(1., travel * c.duration_s / (2 * c.radius_m));
  const double coverage = std::min(1., c.area_m2 / (grid_.cell_m * grid_.cell_m));
  const double decay = std::exp(-c.immersion_m);
  double coupling = 0, column = 0;
  auto i = depth_.size();
  Vec2 launch{};
  for (int j = 1; j <= steps; ++j) {
    const double t = (1 - j / steps) * c.duration_s;
    const Vec2 p{c.position_m.x - t * c.travel_m_s.x, c.position_m.y - t * c.travel_m_s.y};
    const auto at = cell(p);
    if (at == depth_.size() || depth_[at] == 0) {
      continue;
    }
    if (i == depth_.size()) {
      if (pending_count_ == pending_.size()) {
        return {0, {Error::capacity, "Too many lake contacts"}};
      }
      pending_[pending_count_++] = c;
      active_ = true;
      i = at;
      launch = p;
      column = density_kg_m3 * c.area_m2 * std::min(depth_[i], c.radius_m);
      coupling = c.mass_kg / (c.mass_kg + column);
    }
    const double drive = decay * coupling * (c.entry_m_s + travel * swept) / steps;
    const double fraction = std::min(1., c.radius_m / depth_[at]);
    kick(p, c.radius_m, .1 * coverage * fraction * drive, .25 * coverage * drive);

    // Divide the impulse between the two adjacent wet faces per axis.
    // Bound the near-field velocity change for unresolved, shallow contacts.
    const auto react = [&](Faces& faces, std::size_t stride, double impulse) {
      if (impulse == 0) {
        return;
      }
      const double back = at >= stride ? faces.depth[at - stride] : 0;
      const double mass = density_kg_m3 * grid_.cell_m * grid_.cell_m * (back + faces.depth[at]);
      if (mass <= 0) {
        return;
      }
      const double du = std::clamp(impulse / (steps * mass), -.25, .25);
      if (faces.depth[at] > 0) {
        faces.speed[at] += du;
      }
      if (back > 0) {
        faces.speed[at - stride] += du;
      }
    };
    react(east_, 1, c.reaction_ns.x);
    react(north_, grid_.columns, c.reaction_ns.y);
  }
  if (i == depth_.size() || c.entry_m_s <= 0) {
    return {};
  }
  // Spray needs both a fast impact and appreciable transferred momentum.
  const double impact = coupling * (c.entry_m_s + 0.35 * travel);
  const double impulse_ns = column * impact;
  if (drops_.empty() || impact < 1 || impulse_ns < 0.5) {
    return {};
  }
  const auto count =
      std::min(drops_.size(), static_cast<std::size_t>(std::min(32., 2 + impulse_ns)));
  for (std::size_t n = 0; n < count; ++n) {
    const double angle = 2 * std::numbers::pi * random_unit();
    const double radial = impact * (0.15 + 0.3 * random_unit());
    const double up = impact * (0.35 + 0.4 * random_unit());
    drops_[cursor_] = {{clean(launch.x), clean(launch.y), clean(grid_.level_m + height_[i])},
                       {clean(radial * std::cos(angle) + 0.25 * c.travel_m_s.x),
                        clean(radial * std::sin(angle) + 0.25 * c.travel_m_s.y), up},
                       5};
    cursor_ = (cursor_ + 1) % drops_.size();
  }
  return {count, {}};
}

void LakeWaveField::propagate(double dt) noexcept {
  const auto width = grid_.columns;
  const double drag = grid_.damping_per_s * dt / 2;
  const double scale = gravity_m_s2 * dt / grid_.cell_m;
  const auto accelerate = [&](Faces& faces, std::size_t i, std::size_t stride) {
    if (faces.depth[i] > 0) {
      faces.speed[i] = clean(
          ((1 - drag) * faces.speed[i] + scale * (height_[i] - height_[i + stride])) / (1 + drag));
    }
  };
  for (std::size_t i = 0; i < height_.size(); ++i) {
    accelerate(east_, i, 1);
    accelerate(north_, i, width);
  }
  const double retention = std::exp(-2 * dt);
  for (std::size_t i = 0; i < height_.size(); ++i) {
    const auto flux = [](const Faces& faces, std::size_t j) {
      return faces.speed[j] * faces.depth[j];
    };
    // Row ends have zero east flux, so i-1 also works at the start of a row.
    const double x = (i ? flux(east_, i - 1) : 0) - flux(east_, i);
    const double y = (i >= width ? flux(north_, i - width) : 0) - flux(north_, i);
    velocity_[i] = clean((x + y) / grid_.cell_m);
    height_[i] = clean(height_[i] + dt * velocity_[i]);
    foam_[i] = clean(foam_[i] * retention);
  }
}

void LakeWaveField::fly(const WindField& wind) noexcept {
  const double k = grid_.air_drag_per_s;
  // Exact linear drag with locally constant air velocity. Series near zero
  // avoids cancellation in the double integral of exp(-k t).
  const double a = k == 0 ? step_s : -std::expm1(-k * step_s) / k;
  const double b = k * step_s < 1e-5 ? step_s * step_s * (0.5 - k * step_s / 6) : (step_s - a) / k;
  landings_ = 0;
  for (auto& drop : drops_) {
    if (drop.remaining_s == 0) {
      continue;
    }
    auto& p = drop.position_m;
    auto& v = drop.velocity_m_s;
    const auto start = cell({p.x, p.y});
    if (start == depth_.size() || depth_[start] == 0) {
      drop = {};
      continue;
    }
    const double above = p.z - (grid_.level_m + height_[start]);
    const auto air = wind.sample({p.x, p.y, std::max(0., above)});
    if (!air) {
      drop = {};
      continue;
    }
    const auto advance = [&](double& x, double& u, double acceleration) {
      x = clean(x + step_s * u + b * acceleration);
      u = clean(u + a * acceleration);
    };
    advance(p.x, v.x, k * (air.value.x - v.x));
    advance(p.y, v.y, k * (air.value.y - v.y));
    advance(p.z, v.z, k * (air.value.z - v.z) - gravity_m_s2);
    drop.remaining_s = clean(drop.remaining_s - step_s);
    const auto i = cell({p.x, p.y});
    const bool wet = i < depth_.size() && depth_[i] > 0;
    if (wet && p.z <= grid_.level_m + height_[i]) {
      if (grid_.secondary_waves) {
        kick({p.x, p.y}, grid_.cell_m, 0.001 * std::clamp(-v.z, 0., 5.), 0);
      }
      ++landings_;
      drop = {};
    } else if (!wet || drop.remaining_s <= 0) {
      drop = {};
    }
  }
}

Status LakeWaveField::step(const WindField& wind) noexcept {
  if (depth_.empty()) {
    return {Error::initialization, "Lake not configured"};
  }
  completed_count_ = std::exchange(pending_count_, 0);
  std::copy_n(pending_.begin(), completed_count_, completed_.begin());
  if (!active_) {
    landings_ = 0;
    ++tick_;
    return {};
  }
  const double dt = step_s / static_cast<double>(substeps_);
  for (std::size_t s = 0; s < substeps_; ++s) {
    propagate(dt);
  }
  // Local rounding can strand a tiny static offset once every pressure
  // difference is below the face cutoff. Never truncate an active mode.
  const auto quiet = [](double x) { return std::abs(x) < 1e-12; };
  if ((tick_ + 1) % ticks_per_second == 0 && std::ranges::all_of(height_, quiet) &&
      std::ranges::all_of(east_.speed, quiet) && std::ranges::all_of(north_.speed, quiet) &&
      std::ranges::all_of(velocity_, quiet)) {
    if (std::ranges::all_of(foam_, quiet) &&
        std::ranges::none_of(drops_, [](const auto& d) { return d.remaining_s > 0; })) {
      std::ranges::fill(foam_, 0.);
      active_ = false;
    }
    for (auto* values : {&height_, &east_.speed, &north_.speed, &velocity_}) {
      std::ranges::fill(*values, 0.);
    }
  }
  fly(wind);
  ++tick_;
  return {};
}

LakeView LakeWaveField::read() const noexcept {
  return {grid_,
          tick_,
          substeps_,
          landings_,
          courant_,
          depth_,
          height_,
          velocity_,
          foam_,
          drops_,
          std::span(completed_).first(completed_count_)};
}

double LakeWaveField::energy_j() const noexcept {
  if (depth_.empty()) {
    return 0;
  }
  const double dt = step_s / static_cast<double>(substeps_);
  double sum = 0;
  for (std::size_t i = 0; i < height_.size(); ++i) {
    const auto kinetic = [&](const Faces& faces, std::size_t stride) {
      if (faces.depth[i] == 0) {
        return 0.;
      }
      const double du = dt * gravity_m_s2 * (height_[i] - height_[i + stride]) / grid_.cell_m;
      return faces.depth[i] * faces.speed[i] * (faces.speed[i] + du);
    };
    sum +=
        gravity_m_s2 * height_[i] * height_[i] + kinetic(east_, 1) + kinetic(north_, grid_.columns);
  }
  return 0.5 * density_kg_m3 * grid_.cell_m * grid_.cell_m * sum;
}

} // namespace wind::nature
