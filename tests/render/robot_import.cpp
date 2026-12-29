#include "meshlet.hpp"
#include "robot_asset.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <nlohmann/json.hpp>
#include <span>
#include <vector>

namespace {
using Index = std::uint32_t;
auto sorted_faces(const std::vector<Index>& indices) {
  std::vector<std::array<Index, 3>> faces;
  faces.reserve(indices.size() / 3);
  for (std::size_t i = 0; i < indices.size(); i += 3) {
    faces.push_back({indices[i], indices.at(i + 1), indices.at(i + 2)});
  }
  std::ranges::sort(faces);
  return faces;
}

bool check_rigid_clusters(const wind::render::RobotAsset& mesh, nlohmann::json& result) {
  std::vector<wind::assets::RigidVertex> vertices;
  vertices.reserve(mesh.vertices.size());
  for (const auto& v : mesh.vertices) {
    vertices.push_back({v.vertex.position, v.joint});
  }
  wind::assets::RigidClusters a, b;
  if (!wind::assets::build_rigid_clusters(vertices, mesh.indices, a) ||
      !wind::assets::build_rigid_clusters(vertices, mesh.indices, b) || a.indices != b.indices ||
      a.clusters != b.clusters || sorted_faces(mesh.indices) != sorted_faces(a.indices)) {
    return false;
  }
  std::size_t offset = 0;
  for (const auto& c : a.clusters) {
    if (c.first_index != offset || !c.index_count || c.index_count % 3 || c.index_count > 124 * 3 ||
        offset + c.index_count > a.indices.size()) {
      return false;
    }
    const auto joint = vertices.at(a.indices.at(offset)).joint;
    for (Index id : std::span(a.indices).subspan(offset, c.index_count)) {
      const auto& v = vertices.at(id);
      if (v.joint != joint || !(std::hypot(v.position.x - c.center.x, v.position.y - c.center.y,
                                           v.position.z - c.center.z) <= c.radius)) {
        return false;
      }
    }
    offset += c.index_count;
  }
  result["meshlets"] = a.clusters.size();
  return offset == mesh.indices.size();
}
} // namespace

int main(int argc, char** argv) try {
  if (argc != 3) {
    return 2;
  }
  const auto model = wind::capture::load_robot(argv[1], argv[2]);
  if (!model.status) {
    std::cerr << model.status.code << ' ' << model.status.message << '\n';
    return model.status.exit_code;
  }
  using Rig = wind::sim::RobotRig;
  const auto& mesh = *model.asset;
  nlohmann::json result{{"triangles", mesh.indices.size() / 3},
                        {"parts", mesh.parts},
                        {"vertices", mesh.vertices.size()},
                        {"joint_count", mesh.joint_count},
                        {"materials", mesh.materials},
                        {"sha256", mesh.mesh_hash},
                        {"emissive_triangles", mesh.emissive_triangles},
                        {"peak_mm", mesh.max_pivot_error_mm}};
  if (!check_rigid_clusters(mesh, result)) {
    return 1;
  }
  for (std::size_t j = 0; j < Rig::count; ++j) {
    const auto p = model.rig.bind_m[j];
    result["joints"][Rig::names[j]] = {{"parent", j ? Rig::names[Rig::parent[j]] : "World"},
                                       {"mm", {1000 * p.x, 1000 * p.y, 1000 * p.z}}};
  }
  std::array<unsigned, 8> maps{};
  std::array<std::array<bool, 2 * Rig::sole_rim_mm.size()>, 2> pads{};
  unsigned cyan = 0, signal = 0;
  for (const auto index : mesh.indices) {
    const auto& v = mesh.vertices.at(index);
    if (v.joint != Rig::ankle && v.joint != Rig::right_ankle) {
      continue;
    }
    const auto p = v.vertex.position;
    if (p.z > -.066999F) {
      continue;
    }
    const auto point = std::ranges::find_if(Rig::sole_rim_mm, [&](auto xy) {
      return std::abs(std::abs(p.x * 1000) - xy[0]) < .001F &&
             std::abs(p.y * 1000 - xy[1]) < .001F && std::abs(p.z * 1000 + 67) < .001F;
    });
    if (point == Rig::sole_rim_mm.end()) {
      return 1;
    }
    const auto i = static_cast<std::size_t>(point - Rig::sole_rim_mm.begin());
    pads[v.joint == Rig::right_ankle ? 1 : 0][2 * i + (p.x > 0 ? 1U : 0U)] = true;
  }
  for (const auto& foot : pads) {
    if (std::ranges::find(foot, false) != foot.end()) {
      return 1;
    }
    result["sole_vertices"].push_back(foot.size());
  }
  for (const auto& v : mesh.vertices) {
    ++maps.at(v.maps);
    if (v.joint == Rig::head && v.emission.z > 2) {
      ++cyan;
      if (v.vertex.position.y > -.14F) {
        return 1;
      }
    }
    signal += v.emission.x > 1 ? 1U : 0U;
    if (!(v.metallic >= 0 && v.metallic <= 1 && v.roughness > 0 && v.roughness <= 1)) {
      return 1;
    }
  }
  result["eye_vertices"] = cyan;
  result["signal_vertices"] = signal;
  result["map_vertices"] = maps;
  std::cout << result.dump(2) << '\n';
  return maps[0] && maps[1] && maps[2] && maps[5] && cyan && signal && mesh.maps.size() == 349524 &&
                 mesh.vertices.size() == 43469 && mesh.indices.size() == std::size_t{44482} * 3 &&
                 mesh.max_pivot_error_mm < .001F
             ? 0
             : 1;
} catch (const std::exception& error) {
  std::cerr << error.what() << '\n';
  return 1;
}
