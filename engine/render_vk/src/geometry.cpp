#include "geometry.hpp"

#include "error.hpp"
#include "sph.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <numeric>
#include <set>
#include <unordered_map>
#include <utility>
#include <wind/nature/overwash.hpp>
#include <wind/placement/bridge_assembly.hpp>

namespace wind::render {
std::uint32_t object_id(const world::Placement& item) {
  std::uint32_t id = 2166136261U;
  for (const char c : item.id) {
    id = (id ^ static_cast<unsigned char>(c)) * 16777619U;
  }
  return (id & 0x3fffffffU) | 0x40000000U;
}

std::uint32_t plank_id(const world::Placement& item, std::size_t plank) {
  // A separator outside the authoring ID alphabet keeps submeshes distinct.
  auto id = (object_id(item) ^ 0xffU) * 16777619U;
  id = (id ^ static_cast<std::uint32_t>(plank)) * 16777619U;
  return (id & 0x3fffffffU) | 0x40000000U;
}

bool has_scan(const world::Snapshot& snapshot) noexcept {
  return std::ranges::any_of(snapshot.placements,
                             [](const auto& p) { return p.prefab == "boulder_01"; });
}

float sphere_travel(std::uint64_t tick) noexcept {
  const auto phase =
      static_cast<float>(tick % revolution_ticks) / static_cast<float>(revolution_ticks);
  return .27F * std::sin(phase * 2.0F * std::numbers::pi_v<float>);
}

namespace {
float sphere_roughness(std::string_view name) {
  if (!name.starts_with("dielectric-") && !name.starts_with("metal-")) {
    return 0;
  }
  const auto suffix = name.substr(name.find('-') + 1);
  if (suffix == "05") {
    return .05F;
  }
  if (suffix == "25") {
    return .25F;
  }
  if (suffix == "50") {
    return .5F;
  }
  if (suffix == "85") {
    return .85F;
  }
  return 0;
}
} // namespace

world::Status validate_placements(const world::Snapshot& snapshot, const LiveAsset* model) noexcept
    try {
  std::set<std::uint32_t> ids;
  bool ball = false;
  std::size_t model_vertices = 0;
  for (const auto& item : snapshot.placements) {
    if (!ids.emplace(object_id(item)).second) {
      return {2, "ID_CONFLICT", "Duplicate render ID", {}, item.id};
    }
    if (item.prefab == "rock") {
      continue;
    }
    if (item.prefab == "timber-bridge") {
      for (std::size_t i = 0; i < placement::BridgeAssembly::plank_count; ++i) {
        if (!ids.emplace(plank_id(item, i)).second) {
          return {2, "ID_CONFLICT", "Duplicate plank ID", {}, item.id};
        }
      }
      continue;
    }
    if (item.prefab == "live-model") {
      if (!model) {
        return {2, "MISSING_ASSET", "live-model requires --live-asset", {}, item.id};
      }
      model_vertices += model->vertices.size();
      if (model_vertices > 1000000) {
        return {2, "MODEL_BUDGET", "Too many model instances", {}, item.id};
      }
      continue;
    }
    if (item.prefab == "jolt-ball") {
      if (std::exchange(ball, true)) {
        return {2, "MULTIPLE_BALLS", "Only one rolling preview per scene", {}, item.id};
      }
      continue;
    }
    if (item.prefab != "rotor" && item.prefab != "beacon" && item.prefab != "marker" &&
        item.prefab != "gray-card" && item.prefab != "boulder_01" &&
        sphere_roughness(item.prefab) == 0) {
      return {3, "UNKNOWN_PREFAB", item.prefab, {}, item.id};
    }
  }
  return {};
} catch (...) {
  return {4, "OUT_OF_MEMORY", {}, {}, {}};
}

} // namespace wind::render

namespace wind::render::detail {
namespace {

constexpr float tau = std::numbers::pi_v<float> * 2.0F;
constexpr Surface enamel{{0.93F, 0.87F, 0.72F}, 0.35F};
constexpr Surface signal{{1.0F, 0.128F, 0.025F}, 0.32F};
constexpr Surface frame{{0.034F, 0.069F, 0.095F}, 0.48F};
constexpr Surface steel{{0.22F, 0.36F, 0.4F}, 0.38F};
// The survey marker uses a backlit cyan strip to keep its identity in shade.
constexpr Surface mint{{0.005F, 0.22F, 0.22F}, 0.24F, 0.66F};
constexpr Surface ground{{0.117F, 0.161F, 0.046F}, 0.91F};
constexpr Surface pool{{0.009F, 0.043F, 0.050F}, 0.12F};
constexpr Vec3 z_axis{0, 0, 1};
constexpr Vec3 front{0, -1, 0};

struct Builder {
  Geometry scene;
  Vec3 origin{};
  std::uint32_t id{};
  std::uint32_t first{};
  Vec3 pivot{};
  bool moving{};

  void add(Vec3 p, Vec3 normal, Surface material, float wetness_or_depth = 0.0F) {
    scene.vertices.push_back({origin + p,
                              normal,
                              material,
                              id,
                              pivot,
                              moving ? 1.0F : 0.0F,
                              {},
                              {},
                              0,
                              wetness_or_depth});
  }

  void end_draw(Vec3 center, float radius) {
    const auto end = static_cast<std::uint32_t>(scene.vertices.size());
    scene.draws.push_back({origin + center, radius, first, end - first, 0, 0});
    first = end;
  }

  void quad(Vec3 a, Vec3 b, Vec3 c, Vec3 d, Surface material) {
    const Vec3 normal = unit(cross(b - a, c - a));
    for (Vec3 point : {a, b, c, a, c, d}) {
      add(point, normal, material);
    }
  }

  // Closed tapered sections with separate cap normals, in the supplied axial basis.
  void drum(Vec3 base, Vec3 axis, float length, float low, float high, Surface material,
            unsigned sides = 48) {
    constexpr Vec3 tangent{1, 0, 0};
    const Vec3 bitangent = cross(axis, tangent);
    const auto spoke = [&](unsigned index) {
      const float phi = tau * static_cast<float>(index) / static_cast<float>(sides);
      return tangent * std::cos(phi) + bitangent * std::sin(phi);
    };
    const Vec3 top = base + axis * length;
    for (unsigned i = 0; i < sides; ++i) {
      const Vec3 a = spoke(i);
      const Vec3 b = spoke((i + 1) % sides);
      const auto na = unit(a * length + axis * (low - high));
      const auto nb = unit(b * length + axis * (low - high));
      add(base + a * low, na, material);
      add(base + b * low, nb, material);
      add(top + b * high, nb, material);
      add(base + a * low, na, material);
      add(top + b * high, nb, material);
      add(top + a * high, na, material);
      for (const Vec3 p : {top, top + a * high, top + b * high}) {
        add(p, axis, material);
      }
      for (const Vec3 p : {base, base + b * low, base + a * low}) {
        add(p, axis * -1.0F, material);
      }
    }
  }

  void ring(float z, float length, float low, float high, Surface material, unsigned sides = 64) {
    drum({0, 0, z}, z_axis, length, low, high, material, sides);
  }

  void blade(Vec3 hub, float angle) {
    const Vec3 along{std::sin(angle), 0, std::cos(angle)};
    const Vec3 across{std::cos(angle), 0, -std::sin(angle)};
    struct Section {
      float radius, left, right, thickness, pitch;
    };
    constexpr std::array<Section, 5> sails{{
        {0.14F, -0.07F, 0.07F, 0.05F, 0.025F},
        {0.5F, -0.185F, 0.121F, 0.046F, 0.038F},
        {1.26F, -0.116F, 0.094F, 0.03F, 0.018F},
        {1.52F, -0.091F, 0.085F, 0.023F, 0.01F},
        {blade_radius, 0.031F, 0.077F, 0.015F, 0.004F},
    }};
    const auto section = [&](const Section& s) {
      const Vec3 center = hub + along * s.radius;
      const Vec3 l = center + across * s.left + front * s.pitch;
      const Vec3 r = center + across * s.right - front * s.pitch;
      return std::array{l + front * s.thickness, r + front * s.thickness, r - front * s.thickness,
                        l - front * s.thickness};
    };
    auto start = section(sails.front());
    for (std::size_t i = 1; i < sails.size(); ++i) {
      const auto end = section(sails[i]);
      for (std::size_t j = 0; j < start.size(); ++j) {
        const auto k = (j + 1) % start.size();
        quad(start[j], start[k], end[k], end[j], i >= 3 ? signal : enamel);
      }
      start = end;
    }
    quad(start[3], start[2], start[1], start[0], signal);
  }

  void tower() {
    ring(0, 0.09F, 1.29F, 1.29F, frame);
    ring(0.09F, 0.05F, 1.28F, 1.27F, signal);
    ring(0.14F, 0.08F, 1.28F, 1.22F, frame);
    ring(0.22F, 0.035F, 1.12F, 1.1F, steel);
    ring(0.255F, 0.04F, 0.91F, 0.89F, frame);
    ring(0.295F, 0.07F, 0.5F, 0.47F, steel);
    ring(0.365F, 0.12F, 0.36F, 0.32F, signal);
    ring(0.485F, 1.7F, 0.315F, 0.14F, enamel);
    ring(1.84F, 0.055F, 0.182F, 0.176F, frame);
    for (int i = 0; i < 12; ++i) {
      const float angle = tau * static_cast<float>(i) / 12.0F;
      drum({0.666F * std::sin(angle), 0.666F * std::cos(angle), 0.295F}, z_axis, 0.024F, 0.038F,
           0.033F, enamel, 6);
    }
    drum({0, 0.73F, hub_height}, front, 0.66F, 0.16F, 0.25F, enamel);
    drum({0, 0.07F, hub_height}, front, 0.33F, 0.25F, 0.25F, frame);
    drum({0, -0.26F, hub_height}, front, 0.13F, 0.143F, 0.143F, steel);
    end_draw({0, 0, 1.2F}, 1.85F);

    const Vec3 hub{0, -0.39F, hub_height};
    pivot = origin + hub;
    moving = true;
    id |= moving_bit;
    for (int i = 0; i < 3; ++i) {
      blade(hub, tau * static_cast<float>(i) / 3.0F);
    }
    drum(hub - front * 0.075F, front, 0.165F, 0.247F, 0.268F, frame);
    drum(hub + front * 0.09F, front, 0.084F, 0.218F, 0.178F, signal);
    drum(hub + front * 0.174F, front, 0.045F, 0.098F, 0.076F, enamel);
    end_draw(hub, 1.68F);
    moving = false;
  }

  void model(const LiveAsset& asset) {
    // The scan's handedness is always +/-1. A distinct sentinel selects the
    // editable model's base-color slot without changing existing draw IDs.
    for (const auto& v : asset.vertices) {
      scene.vertices.push_back({origin + v.position,
                                v.normal,
                                {asset.color, asset.roughness},
                                id,
                                {},
                                0,
                                v.uv,
                                {0, 0, 0, 2},
                                asset.metallic});
    }
    const auto half = (asset.high - asset.low) * .5F;
    end_draw(asset.low + half, std::sqrt(dot(half, half)));
  }

  void rock(const assets::Scan& scan) {
    for (const auto& v : scan.corners) {
      scene.vertices.push_back(
          {origin + v.position, v.normal, {{1, 1, 1}, 1}, id, {}, 0, v.uv, v.tangent, 0});
    }
    const auto half = (scan.high - scan.low) * .5F;
    end_draw(scan.low + half, std::sqrt(dot(half, half)));
  }

  void material_sphere(float roughness, bool metal, bool rolling, bool dynamic = false) {
    const float radius = dynamic ? 1.0F : .094F;
    const Surface material{metal ? Vec3{.955F, .638F, .538F} : Vec3{.62F, .62F, .62F}, roughness};
    if (rolling || dynamic) {
      id |= moving_bit;
    }
    const auto emit = [&](unsigned i, unsigned j) {
      const float phi = tau * static_cast<float>(i % 64) / 64;
      const float theta = tau * static_cast<float>(j) / 64;
      const Vec3 n{std::cos(phi) * std::sin(theta), std::sin(phi) * std::sin(theta),
                   std::cos(theta)};
      // A contrasting double band makes the rotation of the rigid body legible.
      const auto stripe = j == 13 || j == 19 ? frame : (j >= 14 && j <= 18 ? enamel : signal);
      scene.vertices.push_back({dynamic ? n : origin + n * radius,
                                n,
                                dynamic ? stripe : material,
                                id,
                                {},
                                dynamic ? -2.0F : (rolling ? -1.0F : 0.0F),
                                {},
                                {},
                                metal ? 1.0F : 0.0F});
    };
    for (unsigned j = 0; j < 32; ++j) {
      for (unsigned i = 0; i < 64; ++i) {
        if (j != 0) {
          emit(i, j);
          emit(i, j + 1);
          emit(i + 1, j);
        }
        if (j != 31) {
          emit(i + 1, j);
          emit(i, j + 1);
          emit(i + 1, j + 1);
        }
      }
    }
    end_draw({}, radius + (rolling ? .27F : 0.0F));
    if (dynamic) {
      scene.draws.back().transform = 1U;
    }
  }

  void gray_card() {
    constexpr float r = .115F;
    quad({-r, 0, -r}, {r, 0, -r}, {r, 0, r}, {-r, 0, r}, {{.18F, .18F, .18F}, .85F});
    end_draw({}, .163F);
  }

  void survey_marker(bool beacon) {
    const float h = beacon ? 0.71F : 0.47F;
    ring(0, 0.1F, 0.393F, 0.368F, frame, 12);
    ring(0.1F, h - 0.1F, 0.261F, 0.22F, steel, 12);
    ring(h, 0.05F, 0.25F, 0.25F, frame, 12);
    ring(h + 0.05F, 0.15F, 0.201F, 0.201F, beacon ? signal : mint, 12);
    ring(h + 0.2F, 0.05F, 0.25F, 0.22F, enamel, 12);
    ring(h + 0.25F, 0.04F, 0.17F, 0.15F, frame, 12);
    end_draw({0, 0, 0.5F}, 0.7F);
  }
};

// Smooth deterministic lattice in the horizontal plane. Sample the same
// field across the azimuth seam, including on the two sides of a summit.
float relief_noise(float x, float y) {
  const auto knot = [](int i, int j) {
    auto h = static_cast<unsigned>(i) * 0x9e3779b9U + static_cast<unsigned>(j) * 0x85ebca6bU;
    h = (h ^ (h >> 16U)) * 0x7feb352dU;
    h = (h ^ (h >> 15U)) * 0x846ca68bU;
    return float((h ^ (h >> 16U)) & 65535U) / 32767.5F - 1;
  };
  const auto fade = [](float t) { return t * t * (3 - 2 * t); };
  const auto i = static_cast<int>(std::floor(x)), j = static_cast<int>(std::floor(y));
  const auto u = fade(x - float(i)), v = fade(y - float(j));
  return std::lerp(std::lerp(knot(i, j), knot(i + 1, j), u),
                   std::lerp(knot(i, j + 1), knot(i + 1, j + 1), u), v);
}

// Distant non-interactive scenery. A broad watershed meanders between
// radial samples. Rotated ridged octaves carve branching gullies into its
// flanks. The two ranges have independent divides and exposed rock faces.
Vec3 mountain_point(float a, float t, bool far) {
  const float r = (far ? 2220.F : 1090.F) * (1 + .49F * t);
  float x = r * std::cos(a), y = r * std::sin(a);
  const float scale = far ? 1.75F : 1.F;
  float u = x / (310 * scale), v = y / (310 * scale);
  const float massif = relief_noise(u * .79F + 4.4F, v * .79F - 3.1F);
  const float divide = .64F + .15F * relief_noise(u + 8, v - 3);
  const float slope = t - divide;
  const float apron = slope < 0 ? 1.12F * slope * slope : .74F * slope * slope;
  u += .25F * relief_noise(u * 1.8F, v * 1.8F);
  v += .29F * relief_noise(u * 1.9F + 3, v * 1.9F - 4);
  float folds = 0, amplitude = .094F;
  for (int octave = 0; octave < 5; ++octave) {
    const float ridge = 1 - std::abs(relief_noise(u, v));
    folds += amplitude * (ridge * ridge - .47F);
    amplitude *= .51F * (.54F + .46F * ridge);
    const float next = 1.73F * u - 1.11F * v;
    v = 1.11F * u + 1.73F * v + 11;
    u = next - 7;
  }
  const float elevation = (far ? .162F : .068F) + .071F * massif + folds - apron;
  return {x, y, r * elevation};
}

std::vector<std::uint32_t> mountain_ranges(Builder& builder) {
  constexpr unsigned sectors = 1792, bands = 40;
  std::vector<std::uint32_t> corners;
  corners.reserve(std::size_t{12} * sectors * bands);
  builder.id = 11;
  builder.origin = {};
  builder.moving = false;
  auto& vertices = builder.scene.vertices;
  builder.first = static_cast<unsigned>(vertices.size());
  vertices.reserve(vertices.size() + std::size_t{2} * sectors * (bands + 1));
  for (const bool far : {false, true}) {
    const auto first = static_cast<unsigned>(vertices.size());
    const auto offset = first - builder.first;
    for (unsigned j = 0; j <= bands; ++j) {
      for (unsigned i = 0; i < sectors; ++i) {
        const auto p = mountain_point(tau * float(i) / sectors, float(j) / bands, far);
        builder.add(p, z_axis, {{.045F, .070F, .050F}, .92F});
        if (j != 0) {
          const auto left = offset + (j - 1) * sectors + i;
          const auto right = offset + (j - 1) * sectors + (i + 1) % sectors;
          corners.insert(corners.end(),
                         {left, left + sectors, right, right, left + sectors, right + sectors});
        }
      }
    }
    // Centred differences follow the actual, nonuniform surface.
    for (unsigned j = 0; j <= bands; ++j) {
      const auto row = first + j * sectors;
      for (unsigned i = 0; i < sectors; ++i) {
        const auto k = row + i;
        const auto radial = vertices[j < bands ? k + sectors : k].position -
                            vertices[j > 0 ? k - sectors : k].position;
        const auto lateral = vertices[row + (i + 1) % sectors].position -
                             vertices[row + (i + sectors - 1) % sectors].position;
        vertices[k].normal = unit(cross(radial, lateral));
      }
    }
  }
  builder.end_draw({}, 3600);
  return corners;
}

} // namespace

Geometry geometry(const Frame& data, const assets::Scan* scan,
                  std::span<const assets::Rock> rocks) {
  const auto& snapshot = data.snapshot;
  const auto* model = data.model.get();
  const bool water = data.terrain.water && !data.overwash;
  if (auto status = validate_placements(snapshot, model); !status) {
    throw Failure{std::move(status)};
  }
  Builder builder;
  builder.id = terrain_id;
  std::size_t count = scan ? scan->corners.size() : 0;
  for (const auto& chunk : snapshot.chunks) {
    if (!chunk || chunk->positions.empty() || chunk->positions.size() != chunk->normals.size() ||
        chunk->positions.size() != chunk->shore.size()) {
      fail(3, "INVALID_MESH", "Missing terrain data");
    }
    count += chunk->positions.size() + (water ? 3 * chunk->water.size() : 0);
  }
  for (const auto& item : data.river_rocks) {
    if (item.layer >= rocks.size() || item.lod >= 3 || !(item.scale > 0 && item.scale <= 100) ||
        !std::isfinite(item.yaw) || !(dot(item.center, item.center) < 1e8F)) {
      fail(2, "INVALID_MESH", "Invalid river rock");
    }
    count += rocks[item.layer].lod(item.lod).size();
  }
  builder.scene.vertices.reserve(count + 8192 * snapshot.placements.size() +
                                 (data.robot.asset ? data.robot.asset->vertices.size() : 0));
  for (const auto& chunk : snapshot.chunks) {
    builder.id = !chunk->triangles.empty() && chunk->triangles.front().material_id == rock_id &&
                         std::ranges::all_of(chunk->triangles,
                                             [](const auto& t) { return t.material_id == rock_id; })
                     ? rock_id
                     : terrain_id;
    // Fit a sphere to this mesh alone, including vertical relief and overhangs.
    Vec3 low = chunk->positions.front();
    Vec3 high = low;
    for (const Vec3 p : chunk->positions) {
      low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
      high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    builder.scene.relief |= low.z != 0 || high.z != 0 || !chunk->water.empty();
    const Vec3 center = (low + high) * 0.5F;
    float radius_squared = 0;
    for (std::size_t i = 0; i < chunk->positions.size(); ++i) {
      const Vec3 p = chunk->positions[i];
      builder.add(p, chunk->normals[i], ground, chunk->shore[i].coordinate);
      radius_squared = std::max(radius_squared, dot(p - center, p - center));
    }
    builder.end_draw(center, std::sqrt(radius_squared));
  }
  std::vector<std::vector<std::uint32_t>> rock_indices;
  for (const auto& item : data.river_rocks) {
    auto& local = rock_indices.emplace_back();
    std::unordered_map<std::string_view, std::uint32_t> shared;
    const auto& rock = rocks[item.layer];
    const auto c = std::cos(item.yaw), s = std::sin(item.yaw);
    const auto rotate = [=](Vec3 p) { return Vec3{c * p.x - s * p.y, s * p.x + c * p.y, p.z}; };
    for (const auto& v : rock.lod(item.lod)) {
      // Reuse only bit-identical corners, including the tangent sign and
      // both UV seam coordinates. Keys borrow the immutable loaded scan.
      const auto key = std::string_view(reinterpret_cast<const char*>(&v), sizeof(v));
      const auto [it, inserted] =
          shared.try_emplace(key, static_cast<std::uint32_t>(shared.size()));
      local.push_back(it->second);
      if (!inserted) {
        continue;
      }
      const auto pos = item.center + rotate(v.position - rock.proxy.center) * item.scale;
      const auto t = rotate({v.tangent[0], v.tangent[1], v.tangent[2]});
      builder.scene.vertices.push_back({pos,
                                        rotate(v.normal),
                                        {{1, 1, 1}, 1},
                                        rock_id,
                                        {},
                                        0,
                                        v.uv,
                                        {t.x, t.y, t.z, v.tangent[3]},
                                        float(item.layer)});
    }
    builder.end_draw(item.center, item.scale * rock.proxy.radius);
    builder.scene.solids.push_back({item, rock.proxy});
  }
  add_routes(builder.scene, data);
  builder.first = static_cast<std::uint32_t>(builder.scene.vertices.size());
  for (const auto& placement : snapshot.placements) {
    builder.id = object_id(placement);
    builder.origin = placement.position;
    if (placement.prefab == "timber-bridge" || placement.prefab == "rock") {
      if (placement.prefab == "rock") {
        add_stone(builder.scene, placement);
      } else if (data.terrain.bridges) {
        add_bridge(builder.scene, placement);
      }
      builder.first = static_cast<std::uint32_t>(builder.scene.vertices.size());
    } else if (placement.prefab == "rotor") {
      builder.tower();
    } else if (placement.prefab == "live-model") {
      builder.model(*model);
    } else if (placement.prefab == "boulder_01") {
      if (!scan) {
        fail(2, "MISSING_PACK", "boulder_01 requires a verified package");
      }
      builder.rock(*scan);
    } else if (placement.prefab == "jolt-ball") {
      if (!data.robot.asset) {
        builder.material_sphere(.32F, false, false, true);
      }
    } else if (placement.prefab == "gray-card") {
      builder.gray_card();
    } else if (const auto roughness = sphere_roughness(placement.prefab); roughness > 0) {
      builder.material_sphere(roughness, placement.prefab.starts_with("metal-"),
                              placement.prefab == "dielectric-05" ||
                                  placement.prefab == "metal-05" || placement.prefab == "metal-85");
    } else {
      builder.survey_marker(placement.prefab == "beacon");
    }
  }
  const auto distant_draw = builder.scene.draws.size();
  std::vector<std::uint32_t> distant;
  if (data.effects.horizon) {
    distant = mountain_ranges(builder);
  }
  const auto robot_draw = builder.scene.draws.size();
  const bool show_robot = data.robot.asset && data.effects.draw_robot;
  if (show_robot) {
    // Slot zero holds the culling sphere. All bridges come before the
    // rigid palette, regardless of command order in the scene.
    const auto first = 1 + builder.scene.rest.size();
    for (const auto& v : data.robot.asset->vertices) {
      if (v.joint >= data.robot.joints.size()) {
        fail(3, "MISSING_POSE", "Missing robot joint");
      }
      const float slot = static_cast<float>(first + v.joint);
      builder.scene.vertices.push_back({v.vertex.position,
                                        v.vertex.normal,
                                        {v.base, v.roughness},
                                        robot_id,
                                        {},
                                        -2.0F - slot,
                                        v.vertex.uv,
                                        {v.emission.x, v.emission.y, v.emission.z, 3},
                                        v.metallic,
                                        static_cast<float>(v.maps)});
    }
    builder.origin = {};
    builder.end_draw({}, 1.16F);
    builder.scene.draws.back().transform = 1;
  }
  builder.scene.caster_vertices = builder.first;
  builder.scene.caster_draws = static_cast<std::uint32_t>(builder.scene.draws.size());
  if (water) {
    builder.origin = {};
    builder.id = water_id;
    // A second level must not invalidate the selected pond. Other levels
    // use sky radiance and never sample this projection.
    if (!snapshot.lakes.empty()) {
      builder.scene.mirror_level = snapshot.lakes.front().center.z;
    }
    for (const auto& chunk : snapshot.chunks) {
      if (chunk->water.empty()) {
        continue;
      }
      const Vec3 center = chunk->water.front().front().position;
      float radius_squared = 0;
      for (const auto& face : chunk->water) {
        for (const auto& vertex : face) {
          const float level = vertex.position.z;
          if (!builder.scene.mirror_level) {
            builder.scene.mirror_level = level;
          }
          builder.add(vertex.position, z_axis, pool, vertex.depth_m);
          const auto offset = vertex.position - center;
          radius_squared = std::max(radius_squared, dot(offset, offset));
        }
      }
      builder.end_draw(center, std::sqrt(radius_squared));
    }
    if (builder.scene.caster_draws == builder.scene.draws.size()) {
      builder.scene.mirror_level.reset();
    }
  }
  // Preserve the original corner order (including UV seams and flat-shaded
  // edges) while sharing source vertices across all three camera passes.
  auto& indices = builder.scene.indices;
  std::size_t corners = builder.scene.vertices.size();
  for (const auto& chunk : snapshot.chunks) {
    corners = corners - chunk->positions.size() + 3 * chunk->triangles.size();
  }
  if (show_robot) {
    corners += data.robot.asset->indices.size();
  }
  indices.reserve(corners);
  for (std::size_t i = 0; i < builder.scene.draws.size(); ++i) {
    auto& draw = builder.scene.draws[i];
    const auto base = draw.first;
    draw.first = static_cast<std::uint32_t>(indices.size());
    const auto corner = [&](std::uint32_t index) {
      if (index >= draw.count) {
        fail(3, "INVALID_MESH", "Invalid triangle index");
      }
      indices.push_back(base + index);
    };
    if (i < snapshot.chunks.size()) {
      for (const auto& triangle : snapshot.chunks[i]->triangles) {
        std::ranges::for_each(triangle.indices, corner);
      }
    } else if (i - snapshot.chunks.size() < rock_indices.size()) {
      std::ranges::for_each(rock_indices[i - snapshot.chunks.size()], corner);
    } else if (data.effects.horizon && i == distant_draw) {
      std::ranges::for_each(distant, corner);
    } else if (show_robot && i == robot_draw) {
      std::ranges::for_each(data.robot.asset->indices, corner);
    } else {
      indices.resize(indices.size() + draw.count);
      std::iota(indices.begin() + draw.first, indices.end(), base);
    }
    draw.count = static_cast<std::uint32_t>(indices.size()) - draw.first;
  }
  if (data.overwash && data.terrain.water) {
    const auto g = surface_grid(data);
    const auto first = static_cast<std::uint32_t>(indices.size());
    builder.id = water_id;
    builder.origin = {};
    for (std::uint32_t y = 0; y < g.rows; ++y) {
      for (std::uint32_t x = 0; x < g.columns; ++x) {
        if (data.waves && data.water_tier != WaterTier::off) {
          if (!x || !y) {
            continue;
          }
          // Four private corners per quad permit a cyclic vertex permutation
          // when the higher diagonal changes, without rewriting the index buffer.
          const auto a = static_cast<std::uint32_t>(builder.scene.vertices.size());
          for (auto c : std::array<std::array<unsigned, 2>, 4>{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}}) {
            builder.add({static_cast<float>(g.origin_m.x + (x - .5 + c[0]) * g.cell_m),
                         static_cast<float>(g.origin_m.y + (y - .5 + c[1]) * g.cell_m), 0},
                        z_axis, pool);
            auto& v = builder.scene.vertices.back();
            v.uv = {static_cast<float>(x - 1), static_cast<float>(y - 1)};
            v.pivot = {static_cast<float>(c[0]), static_cast<float>(c[1]), 0};
          }
          indices.insert(indices.end(), {a, a + 1, a + 2, a, a + 2, a + 3});
          continue;
        }
        builder.add({static_cast<float>(g.origin_m.x + (x + .5) * g.cell_m),
                     static_cast<float>(g.origin_m.y + (y + .5) * g.cell_m), 0},
                    z_axis, pool);
        builder.scene.vertices.back().uv = {static_cast<float>(x), static_cast<float>(y)};
        if (x && y) {
          const auto b = static_cast<std::uint32_t>(builder.scene.vertices.size() - 1);
          const auto a = b - static_cast<std::uint32_t>(g.columns);
          indices.insert(indices.end(), {a - 1, a, b, a - 1, b, b - 1});
        }
      }
    }
    // The flight-local bounding sphere is filled from the current field.
    builder.scene.draws.push_back(
        {{}, 0, first, static_cast<std::uint32_t>(indices.size()) - first, 0, 0});
  }
  return std::move(builder.scene);
}

View view_constants(const Frame& frame_data, std::uint32_t draw_count, bool relief) {
  const auto& camera = frame_data.camera;
  const auto look = camera.target - camera.eye;
  const auto side = cross(look, z_axis);
  if (!(dot(side, side) > 1e-8F && std::isfinite(dot(look, look))) ||
      !(camera.vertical_fov_deg >= 5.0F && camera.vertical_fov_deg <= 140.0F)) {
    fail(2, "INVALID_CAMERA", "Expected a nonvertical view and a 5..140 degree vertical FOV");
  }
  const Vec3 forward = unit(look);
  const Vec3 right = unit(side);
  const Vec3 up = cross(right, forward);
  const float sy = 1.0F / std::tan(camera.vertical_fov_deg * tau / 720.0F);
  const float sx = sy * static_cast<float>(height) / static_cast<float>(width);
  const float angle =
      tau * (1.0F / 24.0F + static_cast<float>(frame_data.motion_tick % revolution_ticks) /
                                static_cast<float>(revolution_ticks));
  const auto& effects = frame_data.effects;
  const bool scanned = !relief && has_scan(frame_data.snapshot);
  const bool landscape = !camera.metric_grid && !scanned;
  const unsigned terrain_flags =
      (landscape ? 1U : 0U) | (frame_data.terrain.triplanar ? 2U : 0U) |
      (frame_data.terrain.wetness ? 4U : 0U) | (frame_data.terrain.refraction ? 32U : 0U) |
      (frame_data.terrain.absorption ? 64U : 0U) | (frame_data.terrain.caustics ? 128U : 0U) |
      (frame_data.terrain.meniscus ? 256U : 0U) | (frame_data.terrain.water ? 512U : 0U) |
      (frame_data.overwash && frame_data.terrain.water ? 1024U : 0U) |
      (frame_data.water_tier != WaterTier::off ? 2048U : 0U) |
      (frame_data.rapids.foam ? 65536U : 0U) | (frame_data.rapids.falls ? 131072U : 0U) |
      (frame_data.rapids.sediment > 0 ? 262144U : 0U) |
      (frame_data.rapids.uniform_sediment ? 524288U : 0U) |
      (!frame_data.river_rocks.empty() ? 1048576U : 0U) | (effects.fog ? 1U << 21U : 0U) |
      (effects.fog && effects.clouds ? 1U << 22U : 0U) | (effects.bloom ? 1U << 23U : 0U) |
      (effects.auto_exposure ? 1U << 24U : 0U) |
      (effects.fog && effects.spray_light ? 1U << 25U : 0U) | (effects.horizon ? 1U << 26U : 0U) |
      (effects.fog && effects.volume_shadows ? 1U << 28U : 0U);
  const auto elevation = effects.sun_elevation_deg * tau / 360.0F;
  const Vec3 toward_light{-.8F * std::cos(elevation), -.6F * std::cos(elevation),
                          std::sin(elevation)};
  const unsigned features = (effects.gi ? 32768U : 0U) | (scanned ? 1U : 0U) |
                            (effects.gtao ? 2U : 0U) | (effects.atmosphere ? 4U : 0U) |
                            (effects.normals ? 8U : 0U) | (effects.agx ? 16U : 0U) |
                            (effects.specular ? 32U : 0U) | (effects.robot_lights ? 128U : 0U) |
                            (effects.robot_maps ? 256U : 0U);
  return {camera.eye,
          angle,
          right,
          sx,
          up,
          sy,
          forward,
          near_m,
          effects.horizon ? horizon_m : far_m,
          draw_count,
          frame_data.shadows ? 1U | (effects.csm ? 2U : 0U) | (effects.contacts ? 4U : 0U) |
                                   (effects.csm && effects.pcss ? 16U : 0U)
                             : 0U,
          features,
          toward_light,
          !frame_data.river_rocks.empty() ? 12.F
          : landscape                     ? 46.0F
                                          : (scanned ? 3.5F : 8.0F),
          sphere_travel(frame_data.motion_tick),
          terrain_flags};
}
} // namespace wind::render::detail
