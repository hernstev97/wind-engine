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
} // namespace wind::render
