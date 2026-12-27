#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <wind/placement/path_spline.hpp>
#include <wind/placement/prop_placer.hpp>

namespace wind::world {
struct Placement;
struct Status;
} // namespace wind::world

namespace wind::placement {

enum class Prop : std::uint8_t { rock, ball, bridge };

inline constexpr float ball_radius_m = 0.5F;
inline constexpr float rock_radius_m = 0.72F;
inline constexpr float landing_m = 1.50F;
inline constexpr float deck_half_width_m = 1.40F;
inline constexpr std::size_t weak_plank = 0;
inline constexpr std::size_t max_bridges = 12;
inline constexpr std::size_t max_bodies = 128;

// The cursor, command encoder and placement validator use the same metre values.
// For a sphere, center_m is offset by one radius along the supporting face normal.
struct Proposal {
  PlacementCode code{PlacementCode::OUT_OF_BOUNDS};
  world::Vec3 foot_m{}, end_m{}, center_m{};
  [[nodiscard]] explicit operator bool() const noexcept {
    return code == PlacementCode::OK;
  }
};

struct Crossing {
  std::size_t path{}, span{};
  Proposal bridge;
};

// Immutable revision data. Building can allocate. Cursor queries only read the cache.
struct Layout {
  std::vector<PathSpline> paths;
  std::vector<Crossing> crossings;
  std::size_t bodies{};
  [[nodiscard]] world::Status build(const world::Snapshot& scene) noexcept;
  [[nodiscard]] Proposal preview(const world::Snapshot& scene, Prop prop,
                                 world::Vec3 cursor_m) const noexcept;
};

[[nodiscard]] world::Vec3 ball_center(const world::Snapshot& scene,
                                      const world::Placement& item) noexcept;
// Three rings of eight points, shared by the rendered stone and its convex hull.
[[nodiscard]] std::array<world::Vec3, 24> rock_points(world::Vec3 foot_m) noexcept;
} // namespace wind::placement
