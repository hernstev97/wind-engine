#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include <wind/world/terrain.hpp>

namespace wind::render {

struct ModelVertex {
  world::Vec3 position, normal;
  std::array<float, 2> uv;
};

// One checked generation. Both the scene and reflection pass see these
// same bytes, even while the next file is being decoded.
struct LiveAsset {
  std::vector<ModelVertex> vertices;
  std::vector<unsigned char> rgba;
  std::uint32_t width{}, height{};
  world::Vec3 low{}, high{}, color{};
  float roughness{}, metallic{};
  std::string manifest_hash, mesh_hash, texture_hash;
};
struct RobotVertex {
  ModelVertex vertex; // local to one rigid joint
  world::Vec3 base, emission;
  float roughness{}, metallic{};
  std::uint32_t joint{}, maps{};
};

struct RobotAsset {
  static constexpr std::uint32_t map_side = 256, mip_count = 9;
  std::vector<RobotVertex> vertices;
  std::vector<std::uint32_t> indices;
  // R = linear enamel, G = powder roughness, B = lathe roughness. The
  // source maps share UVs and have a constant metallic multiplier of one.
  std::vector<unsigned char> maps;
  std::string mesh_hash;
  std::uint32_t joint_count{}, materials{}, parts{}, emissive_triangles{};
  float max_pivot_error_mm{};
};
} // namespace wind::render
