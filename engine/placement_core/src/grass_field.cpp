#include <array>
#include <cmath>
#include <utility>
#include <wind/placement/grass_field.hpp>
#include <wind/placement/meadow_ring.hpp>

namespace wind::placement {
namespace {
constexpr std::uint64_t period = 8ULL * nature::ticks_per_second;
constexpr nature::Vec2 reference_breeze{3.8, 1.1};

// Stagger the fronts across the prevailing flow. All lobes taper to zero
// at the period boundary. The spring and contact clocks run continuously.
nature::Status breeze(nature::WindField& wind) noexcept {
  constexpr std::array gusts{nature::Gust{{-18, -10, .3}, {10, .2, 0}, {5.8, 2.8, 0}, 7.5, 0, 4},
                             nature::Gust{{-28, -5, .3}, {10, 1.5, 0}, {4.8, -5, 0}, 10, .8, 6},
                             nature::Gust{{-29, 9, .3}, {9, 1, 0}, {5, 3.4, 0}, 12, 0, 7},
                             nature::Gust{{-20, -17, .3}, {11, 3, 0}, {6.5, -.8, 0}, 7, 3.2, 4.8},
                             nature::Gust{{-15, -8, .3}, {10, -2, 0}, {4, 3.6, 0}, 6, 4.6, 3.4},
                             nature::Gust{{-22, 5, .3}, {10, 0, 0}, {4.2, -4, 0}, 8, 3, 5}};
  return wind.reset({reference_breeze}, gusts);
}
} // namespace

nature::Status wind_at(nature::WindField& field, std::uint64_t tick) noexcept {
  if (auto result = breeze(field); !result) {
    return result;
  }
  for (auto steps = tick % period; steps != 0; --steps) {
    field.step();
  }
  return {};
}

GrassField::GrassField() noexcept = default;
GrassField::~GrassField() = default;
GrassField::GrassField(GrassField&&) noexcept = default;
GrassField& GrassField::operator=(GrassField&&) noexcept = default;

std::optional<MeadowRingStats> GrassField::ring_stats() const noexcept {
  return ring_ && ring_->initialized() ? std::optional(ring_->stats()) : std::nullopt;
}

nature::Status GrassField::build(const world::Snapshot& scene, std::span<const PathSpline> paths,
                                 bool wind, bool shelter,
                                 std::span<const WindObstacle> obstacles) noexcept {
  GrassField next;
  if (auto result = next.packer_.build(scene, paths, {.path_margin_mm = 290}); !result) {
    return result;
  }
  if (auto result = next.field_.reset(grid); !result) {
    return result;
  }
  next.windy_ = wind;
  next.sheltered_ = shelter;
  if (shelter) {
    if (auto result = next.shelter_grid_.build(scene, obstacles); !result) {
      return result;
    }
    if (auto result =
            next.shelter_grid_.bake_canopy(static_cast<float>(grid.height_m), reference_breeze);
        !result) {
      return result;
    }
    if (auto result = next.shelter_grid_.fill_meadow(grid, reference_breeze, next.shelter_scratch_);
        !result) {
      return result;
    }
    if (auto result = next.field_.set_shelter(next.shelter_scratch_); !result) {
      return result;
    }
  }
  if (auto result = next.pack(); !result) {
    return result;
  }
  *this = std::move(next);
  return {};
}

nature::Status GrassField::build_ring(const world::Snapshot& scene,
                                      std::span<const PathSpline> paths, bool wind,
                                      MeadowRingConfig config, world::Vec3 initial_eye,
                                      bool shelter,
                                      std::span<const WindObstacle> obstacles) noexcept {
  GrassField next;
  next.ring_ = std::make_unique<MeadowStreamingRing>();
  if (auto result = next.ring_->init(scene, paths, config, next.packer_, initial_eye); !result) {
    return result;
  }
  const auto stats = next.ring_->stats();
  auto shifted = grid;
  const double ring_center_x =
      (static_cast<double>(stats.origin_tx) + 0.5 * static_cast<double>(stats.tiles_per_axis)) *
      static_cast<double>(config.tile_size_m);
  const double ring_center_y =
      (static_cast<double>(stats.origin_ty) + 0.5 * static_cast<double>(stats.tiles_per_axis)) *
      static_cast<double>(config.tile_size_m);
  const double half_field_x = 0.5 * static_cast<double>(grid.columns) * grid.cell_m;
  const double half_field_y = 0.5 * static_cast<double>(grid.rows) * grid.cell_m;
  shifted.origin_m = {
      std::round((ring_center_x - half_field_x) / grid.cell_m) * grid.cell_m,
      std::round((ring_center_y - half_field_y) / grid.cell_m) * grid.cell_m,
  };
  if (auto result = next.field_.reset(shifted); !result) {
    return result;
  }
  next.windy_ = wind;
  next.sheltered_ = shelter;
  if (shelter) {
    if (auto result = next.shelter_grid_.build(scene, obstacles); !result) {
      return result;
    }
    if (auto result =
            next.shelter_grid_.bake_canopy(static_cast<float>(shifted.height_m), reference_breeze);
        !result) {
      return result;
    }
    if (auto result =
            next.shelter_grid_.fill_meadow(shifted, reference_breeze, next.shelter_scratch_);
        !result) {
      return result;
    }
    if (auto result = next.field_.set_shelter(next.shelter_scratch_); !result) {
      return result;
    }
  }
  if (auto result = next.pack(); !result) {
    return result;
  }
  *this = std::move(next);
  return {};
}

nature::Status GrassField::update_camera(world::Vec3 eye_m) noexcept {
  if (!ring_ || !ring_->initialized()) {
    return {};
  }
  const auto before = ring_->stats();
  if (auto result = ring_->update(eye_m, packer_); !result) {
    return result;
  }
  const auto after = ring_->stats();
  if (after.origin_tx == before.origin_tx && after.origin_ty == before.origin_ty) {
    return {};
  }
  const auto cfg = ring_->config();
  const double ring_center_x =
      (static_cast<double>(after.origin_tx) + 0.5 * static_cast<double>(after.tiles_per_axis)) *
      static_cast<double>(cfg.tile_size_m);
  const double ring_center_y =
      (static_cast<double>(after.origin_ty) + 0.5 * static_cast<double>(after.tiles_per_axis)) *
      static_cast<double>(cfg.tile_size_m);
  const double half_field_x = 0.5 * static_cast<double>(grid.columns) * grid.cell_m;
  const double half_field_y = 0.5 * static_cast<double>(grid.rows) * grid.cell_m;
  const auto current_origin = field_.read().grid.origin_m;
  const auto dx_cells = static_cast<std::int64_t>(
      std::llround((ring_center_x - half_field_x - current_origin.x) / grid.cell_m));
  const auto dy_cells = static_cast<std::int64_t>(
      std::llround((ring_center_y - half_field_y - current_origin.y) / grid.cell_m));
  if (auto result = field_.shift_origin(dx_cells, dy_cells); !result) {
    return result;
  }
  if (sheltered_ && shelter_grid_.valid()) {
    // Re-sample shelter for the shifted origin using pre-allocated scratch (zero allocations).
    if (auto result =
            shelter_grid_.fill_meadow(field_.read().grid, reference_breeze, shelter_scratch_);
        !result) {
      return result;
    }
    if (auto result = field_.set_shelter(shelter_scratch_); !result) {
      return result;
    }
  }
  return packer_.update_from_meadow(field_.read());
}

nature::Status GrassField::step(nature::Vec2 point_m, double impulse_ns) noexcept {
  if (!(impulse_ns >= 0 && std::isfinite(impulse_ns))) {
    return {nature::Error::invalid_input, "Invalid terrain impulse"};
  }
  // A 0.5 m sphere intersects the 0.3 m canopy in a disk of radius 0.458 m.
  // Jolt already integrated gravity. Feed only the measured upward reaction.
  constexpr double footprint_m = .458;
  const nature::Track track{previous_.value_or(point_m), point_m, footprint_m, 0, impulse_ns};
  if (auto result = step({&track, impulse_ns > 0 ? 1U : 0U}); !result) {
    return result;
  }
  previous_ = impulse_ns > 0 ? std::optional(point_m) : std::nullopt;
  return {};
}

nature::Status GrassField::step(std::span<const nature::Track> contacts) noexcept {
  if (windy_ && wind_.tick() % period == 0) {
    if (auto result = breeze(wind_); !result) {
      return result;
    }
  }
  wind_.step();
  previous_.reset();
  return field_.step(wind_, contacts);
}

nature::Status GrassField::pack() noexcept {
  return packer_.update_from_meadow(field_.read());
}
} // namespace wind::placement
