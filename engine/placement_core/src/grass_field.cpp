#include <array>
#include <cmath>
#include <utility>
#include <wind/placement/grass_field.hpp>

namespace wind::placement {
namespace {
constexpr std::uint64_t period = 8ULL * nature::ticks_per_second;

// Stagger the fronts across the prevailing flow. All lobes taper to zero
// at the period boundary. The spring and contact clocks run continuously.
nature::Status breeze(nature::WindField& wind) noexcept {
  constexpr std::array gusts{nature::Gust{{-18, -10, .3}, {10, .2, 0}, {5.8, 2.8, 0}, 7.5, 0, 4},
                             nature::Gust{{-28, -5, .3}, {10, 1.5, 0}, {4.8, -5, 0}, 10, .8, 6},
                             nature::Gust{{-29, 9, .3}, {9, 1, 0}, {5, 3.4, 0}, 12, 0, 7},
                             nature::Gust{{-20, -17, .3}, {11, 3, 0}, {6.5, -.8, 0}, 7, 3.2, 4.8},
                             nature::Gust{{-15, -8, .3}, {10, -2, 0}, {4, 3.6, 0}, 6, 4.6, 3.4},
                             nature::Gust{{-22, 5, .3}, {10, 0, 0}, {4.2, -4, 0}, 8, 3, 5}};
  return wind.reset({{3.8, 1.1}}, gusts);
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

nature::Status GrassField::build(const world::Snapshot& scene, std::span<const PathSpline> paths,
                                 bool wind) noexcept {
  GrassField next;
  if (auto result = next.packer_.build(scene, paths, {.path_margin_mm = 290}); !result) {
    return result;
  }
  if (auto result = next.field_.reset(grid); !result) {
    return result;
  }
  next.windy_ = wind;
  if (auto result = next.pack(); !result) {
    return result;
  }
  *this = std::move(next);
  return {};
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
