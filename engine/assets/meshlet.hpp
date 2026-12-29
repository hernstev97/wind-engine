#pragma once

#include "scan.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace wind::assets {

inline constexpr unsigned cluster_vertices = 64, cluster_triangles = 124;

struct Cluster {
  world::Vec3 center;
  float radius{};
  world::Vec3 axis;
  // Sine of the maximum geometric face angle. 1 disables cone rejection.
  // For a perspective eye, include radius in the test against center - eye.
  float cutoff{1};
  std::uint32_t first_index{}, index_count{};
  bool operator==(const Cluster&) const = default;
};
static_assert(sizeof(Cluster) == 40);

struct ClusterMesh {
  std::vector<Corner> vertices;
  std::vector<std::uint32_t> indices;
  std::vector<Cluster> clusters;
};

// Setup only. Exact corner equivalence preserves UV, normal and tangent seams.
// Each draw indexes the shared vertex array with a zero vertex offset.
[[nodiscard]] world::Status build_clusters(std::span<const Corner> corners,
                                           ClusterMesh& result) noexcept;

// Indexed rigid geometry (e.g. unit-07). Keep vertex IDs, material attributes
// and joint-local coordinates. No cluster crosses a joint boundary.
struct RigidVertex {
  world::Vec3 position;
  std::uint32_t joint{};
};
struct RigidClusters {
  std::vector<std::uint32_t> indices;
  std::vector<Cluster> clusters;
};
[[nodiscard]] world::Status build_rigid_clusters(std::span<const RigidVertex> vertices,
                                                 std::span<const std::uint32_t> indices,
                                                 RigidClusters& result) noexcept;

} // namespace wind::assets
