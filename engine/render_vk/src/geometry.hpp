#pragma once
#include "scan.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>
#include <wind/render/renderer.hpp>

namespace wind::render::detail {
using world::Vec3;

inline Vec3 operator+(Vec3 a, Vec3 b) {
  return {a.x + b.x, a.y + b.y, a.z + b.z};
}
inline Vec3 operator-(Vec3 a, Vec3 b) {
  return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline Vec3 operator*(Vec3 a, float b) {
  return {a.x * b, a.y * b, a.z * b};
}
inline float dot(Vec3 a, Vec3 b) {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline Vec3 cross(Vec3 a, Vec3 b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline Vec3 unit(Vec3 a) {
  return a * (1.0F / std::sqrt(dot(a, a)));
}

struct Surface {
  Vec3 rgb;
  float roughness;
  float emission{};
};

struct Vertex {
  Vec3 position;
  Vec3 normal;
  Surface surface;
  std::uint32_t object_id;
  Vec3 pivot;
  float moving;
  std::array<float, 2> uv{};
  std::array<float, 4> tangent{};
  float metal{};
  float wetness_or_depth{};
};

struct Draw {
  Vec3 center;
  float radius;
  std::uint32_t first, count, transform, pad1;
};
static_assert(sizeof(Draw) == 32);

struct RiverSolid {
  RiverRock instance;
  assets::RockProxy proxy;
};
struct Geometry {
  std::vector<RiverSolid> solids;
  std::vector<Vertex> vertices;
  std::vector<std::uint32_t> indices;
  std::vector<Draw> draws;
  std::vector<RigidTransform> rest;
  std::uint32_t caster_vertices{}, caster_draws{};
  bool relief{};
  std::optional<float> mirror_level;
};

struct CliffProbes {
  float scale{};
  std::vector<unsigned> cells;
};

[[nodiscard]] std::vector<unsigned> surface_probes(const Geometry& mesh, bool scanned, bool river,
                                                   std::span<const RiverRock> cliffs,
                                                   std::span<const assets::Rock> rocks,
                                                   CliffProbes* cache);

struct View {
  Vec3 eye;
  float angle;
  Vec3 right;
  float scale_x;
  Vec3 up;
  float scale_y;
  Vec3 forward;
  float near_clip;
  float far_clip;
  std::uint32_t draw_count, shadows, features;
  Vec3 toward_light;
  float shadow_radius;
  float travel;
  std::uint32_t terrain_flags{};
  float mirror_level{};
  std::uint32_t image_size{}; // width:height packed into the 128-byte push constant range
  float brush_x{}, brush_y{}, brush_radius{};
  std::uint32_t brush_tool{};
};
static_assert(sizeof(View) == 128);

[[nodiscard]] View view_constants(const Frame& frame, std::uint32_t draw_count, bool relief);
[[nodiscard]] Geometry geometry(const Frame& frame, const assets::Scan* scan,
                                std::span<const assets::Rock> rocks = {});
void add_routes(Geometry& scene, const Frame& frame);
void add_bridge(Geometry& scene, const world::Placement& item);
void add_stone(Geometry& scene, const world::Placement& item);
inline constexpr float hub_height = 2.22F;
} // namespace wind::render::detail
