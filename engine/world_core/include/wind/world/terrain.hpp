#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace wind::world {

// Right-handed, Z up. All positions, ray lengths and distances are in meters.
struct Vec3 {
  float x{}, y{}, z{};
  bool operator==(const Vec3&) const = default;
};

struct Triangle {
  std::array<std::uint32_t, 3> indices{};
  std::uint32_t material_id{};
  bool operator==(const Triangle&) const = default;
};

struct Hit {
  Vec3 position, normal;
  float distance{};
  std::uint32_t chunk_id{}, material_id{};
};

// One normal per position. CCW triangles carry per-face material IDs.
struct TerrainChunkMesh {
  std::uint32_t id{};
  std::vector<Vec3> positions, normals;
  std::vector<Triangle> triangles;

  // Two-sided. Returns the closest intersection along the ray, including its endpoints.
  [[nodiscard]] std::optional<Hit> raycast(Vec3 origin, Vec3 direction,
                                           float max_distance) const noexcept;
};

} // namespace wind::world
