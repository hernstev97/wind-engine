#pragma once

#include <algorithm>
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

// The free surface is separate from the solid faces used for collision and queries.
struct FlowProbe {
  Vec3 position_m{}, velocity_m_s{}; // XY sample position and free-surface Z
  float depth_m{};
};

struct WaterVertex {
  Vec3 position;
  float depth_m{};
  bool operator==(const WaterVertex&) const = default;
};

// Interpolate the signed band coordinate before saturation. Clamping at the
// vertices would leave a sawtooth along steep banks that cross a single face.
struct ShoreSample {
  float coordinate{}; // 0 at the dry edge, 1 at the waterline
  [[nodiscard]] float wetness() const noexcept {
    const float t = std::clamp(coordinate, 0.0F, 1.0F);
    return t * t * (3.0F - 2.0F * t);
  }
  bool operator==(const ShoreSample&) const = default;
};

// One normal and shore sample per solid position. Triangles are CCW.
struct TerrainChunkMesh {
  std::uint32_t id{};
  std::vector<Vec3> positions, normals;
  std::vector<Triangle> triangles;
  std::vector<ShoreSample> shore;
  std::vector<std::array<WaterVertex, 3>> water;

  // Two-sided. Returns the closest intersection along the ray, including its endpoints.
  [[nodiscard]] std::optional<Hit> raycast(Vec3 origin, Vec3 direction,
                                           float max_distance) const noexcept;
};

} // namespace wind::world
