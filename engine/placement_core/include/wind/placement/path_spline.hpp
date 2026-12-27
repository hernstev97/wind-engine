#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include <wind/nature/types.hpp>
#include <wind/world/terrain.hpp>

namespace wind::world {
struct Path;
struct Snapshot;
} // namespace wind::world

namespace wind::placement {

struct PathPoint {
  std::int32_t x_mm{}, y_mm{};
  bool operator==(const PathPoint&) const = default;
};

struct PathOptions {
  std::int32_t max_spacing_mm{125};
  float origin_z_m{64.0F}, max_drop_m{128.0F};
};

struct PathSample {
  double arc_mm{};                     // distance along the planar spline, including crossings
  world::Vec3 position_m{}, tangent{}; // unit tangent lifted onto the supporting face
  std::int32_t width_mm{};
  bool operator==(const PathSample&) const = default;
};

struct PathStripMesh {
  std::vector<world::Vec3> positions_m, normals;
  std::vector<std::array<std::uint32_t, 3>> triangles;
  bool operator==(const PathStripMesh&) const = default;
};

struct BridgeSpan {
  double begin_mm{}, end_mm{};
  world::Vec3 begin_m{}, end_m{}; // projected centre points of the two cross sections
  bool operator==(const BridgeSpan&) const = default;
};

class PathSpline {
public:
  // Rebuild from integer authoring points or an immutable world route. Errors retain the old path.
  [[nodiscard]] nature::Status build(const world::Snapshot& scene,
                                     std::span<const PathPoint> points, std::int32_t width_mm,
                                     PathOptions options = {}) noexcept;
  [[nodiscard]] nature::Status build(const world::Snapshot& scene, const world::Path& path,
                                     PathOptions options = {}) noexcept;

  [[nodiscard]] std::span<const PathSample> samples() const noexcept {
    return samples_;
  }
  [[nodiscard]] const PathStripMesh& strip() const noexcept {
    return strip_;
  }
  [[nodiscard]] std::span<const BridgeSpan> crossings() const noexcept {
    return crossings_;
  }
  // Nearest XY distance to the sampled centre segments, including bridge approaches.
  // Compare to width_mm / 2 plus the vegetation clearance. Empty paths return infinity.
  [[nodiscard]] double distance_to_path_mm(std::int32_t x_mm, std::int32_t y_mm) const noexcept;
  // Bounded search for scatter passes. The closed exclusion radius includes the extra margin.
  [[nodiscard]] bool excludes_vegetation(std::int32_t x_mm, std::int32_t y_mm,
                                         std::uint32_t margin_mm = 0) const noexcept;
  // Cached XY masks are reusable only for the same authored controls and width.
  [[nodiscard]] bool matches_route(const world::Path& path) const noexcept;

private:
  struct Node {
    double x_min{}, x_max{}, y_min{}, y_max{};
    std::size_t first{}, last{}, right{};
  };
  [[nodiscard]] nature::Status build_strip(const world::Snapshot& scene, PathOptions options);
  std::size_t index_segments(std::size_t first, std::size_t last);
  [[nodiscard]] double nearest(std::size_t node, double x, double y, double best_sq) const noexcept;
  std::vector<PathPoint> controls_;
  std::vector<PathSample> samples_;
  PathStripMesh strip_;
  std::vector<BridgeSpan> crossings_;
  std::vector<Node> nodes_;
};

} // namespace wind::placement
