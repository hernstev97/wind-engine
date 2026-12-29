#pragma once
#include "river.hpp"

#include <wind/world/world.hpp>

namespace wind::capture {
inline constexpr int half_life_ticks = 60;

// A closed flume with a sloping shelf, a summit and a separate dry hollow.
// Both the solid triangles and the hydraulic obstacle use the same positions.
struct Basin {
  explicit Basin(int shift);
  world::Snapshot scene;
  nature::Overwash water;
  void advance();
};
} // namespace wind::capture
