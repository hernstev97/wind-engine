#include "meshlet.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>

namespace {
using namespace wind::assets;
using Index = std::uint32_t;

bool seams_and_winding() {
  const Corner a{{0, 0, 0}, {0, 0, -1}, {0, 0}, {1, 0, 0, 1}};
  Corner b = a, c = a;
  b.position.x = 1;
  c.position.y = 1;
  auto seam = a;
  seam.tangent[3] = -1;
  auto uv = b;
  uv.uv[1] = 1;
  ClusterMesh mesh;
  if (!build_clusters(std::array{a, b, c, seam, uv, c}, mesh) || mesh.vertices.size() != 5 ||
      mesh.clusters.size() != 1 || mesh.clusters[0].axis.z != 1 ||
      mesh.clusters[0].cutoff > .0001F || mesh.indices != std::vector<Index>{0, 1, 2, 3, 4, 2}) {
    return false;
  }
  return build_clusters(std::array{a, b, c, a, c, b}, mesh) && mesh.clusters.size() == 1 &&
         mesh.clusters[0].cutoff == 1;
}

bool invalid_input() {
  const std::array<RigidVertex, 4> vertices{
      {{{0, 0, 0}, 0}, {{1, 0, 0}, 0}, {{0, 1, 0}, 0}, {{0, 1, 0}, 1}}};
  RigidClusters out;
  if (!build_rigid_clusters(vertices, std::array{0U, 1U, 2U}, out)) {
    return false;
  }
  const auto saved = out;
  for (const auto& indices :
       std::array<std::array<Index, 3>, 4>{{{4, 1, 2}, {0, 1, 4}, {0, 1, 3}, {0, 0, 2}}}) {
    auto err = build_rigid_clusters(vertices, indices, out);
    if (err || err.exit_code != 2 || out.indices != saved.indices ||
        out.clusters != saved.clusters) {
      return false;
    }
  }
  std::array<Corner, 3> corners{};
  corners[1].position.x = 1;
  corners[2].position.y = 1;
  ClusterMesh mesh;
  if (!build_clusters(corners, mesh)) {
    return false;
  }
  const auto* original = mesh.vertices.data();
  corners[0].uv[0] = std::numeric_limits<float>::quiet_NaN();
  return !build_clusters(corners, mesh) && !build_clusters({}, mesh) &&
         !build_clusters(std::span(corners).first(2), mesh) && mesh.vertices.data() == original;
}

bool limits() {
  std::vector<RigidVertex> vertices;
  std::vector<Index> indices;
  RigidClusters out;
  for (Index i = 0; i < 125; ++i) {
    vertices.push_back({{0, 0, 0}, 1});
    vertices.push_back({{1, 0, 0}, 1});
    vertices.push_back({{0, 1, 0}, 1});
    indices.insert(indices.end(), {0, 1, 2});
  }
  if (!build_rigid_clusters(vertices, indices, out) || out.indices != indices ||
      out.clusters.size() < 2) {
    return false;
  }
  for (Index i = 0; i < indices.size(); ++i) {
    indices[i] = i;
  }
  return build_rigid_clusters(vertices, indices, out) && out.indices == indices &&
         std::ranges::all_of(out.clusters, [](const Cluster& c) { return c.index_count <= 64; });
}
} // namespace

int main() {
  if (!seams_and_winding() || !invalid_input() || !limits()) {
    std::fputs("Meshlet seam, malformed data, winding or size check failed\n", stderr);
    return 1;
  }
  return 0;
}
