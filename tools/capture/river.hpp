#pragma once

#include <wind/nature/overwash.hpp>
#include <wind/render/renderer.hpp>

namespace wind::capture {
inline constexpr int side = 80;
inline constexpr double spacing = .12;

namespace river {
inline constexpr render::Camera hero{{3.25F, 3.55F, 3.15F}, {-1.F, 0, -.52F}, 41};
inline constexpr render::Camera lip{{4.08F, 3.34F, .56F}, {.74F, .22F, -1.54F}, 49};
inline constexpr render::Camera rocks{{-.28F, 1.71F, 2.25F}, {-1.88F, .1F, 0}, 39};
inline constexpr render::Camera vista{{4.42F, 1.1F, .82F}, {.42F, .05F, -.53F}, 78};
inline constexpr render::Rapids falls{true, true, 1, 1.65F};

[[nodiscard]] render::Camera travel(float time);
} // namespace river

// Only the mesh, initial depths and open boundary conditions are prescribed.
// No emitter, river spline or flow map is part of this fixture.
struct Reach {
  world::Snapshot scene;
  nature::Overwash water;
  bool dry_bed{}, plunge_pool{};
  std::vector<render::RiverRock> scans;
  Reach(bool step, bool stones, bool wall = false, float shift = 0, bool optics = false,
        bool dry = false, bool valley = false, bool showcase = false);
  void bind(render::Frame& frame, const nature::OverwashView& seed, render::Rapids effects) const;
};
} // namespace wind::capture
