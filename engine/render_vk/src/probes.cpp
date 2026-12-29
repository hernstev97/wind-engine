#include "geometry.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace wind::render::detail {
namespace {
// World-anchored surface probes. Store a geometric normal and sqrt-encoded
// diffuse reflectance. Empty cells are zero. Light is evaluated at draw time.
unsigned pack(const Vertex& v, Vec3 n, bool scanned, bool river) {
  Vec3 rho = v.surface.rgb * (1 - v.metal);
  if (std::abs(v.tangent[3]) == 1) {
    // Linear averages from the coarsest color mips, in river_materials order.
    constexpr std::array<Vec3, 6> stone{{{.178F, .120F, .078F},
                                         {.175F, .102F, .050F},
                                         {.195F, .105F, .054F},
                                         {.195F, .105F, .050F},
                                         {.188F, .122F, .076F},
                                         {.087F, .051F, .025F}}};
    rho = stone.at(river ? static_cast<unsigned>(v.metal) : 0U);
  } else if (v.object_id == terrain_id || v.object_id == rock_id) {
    if (river) {
      rho =
          v.position.z < -.18F && n.z > .8F ? Vec3{.235F, .198F, .159F} : Vec3{.171F, .162F, .107F};
    } else {
      rho = scanned ? Vec3{.0865F, .0529F, .0296F} : Vec3{.045F, .065F, .060F};
    }
  }
  const auto bits = [](float x) {
    return static_cast<unsigned>(std::lround(std::clamp(x, 0.F, 1.F) * 31));
  };
  const auto color = [&](float x) { return bits(std::sqrt(std::max(x, 0.F))); };
  return (bits(.5F + .5F * n.x) | bits(.5F + .5F * n.y) << 5U | bits(.5F + .5F * n.z) << 10U |
          color(rho.x) << 15U | color(rho.y) << 20U | color(rho.z) << 25U);
}

float support(Vec3 n) {
  return .5F * (std::abs(n.x) + std::abs(n.y) + std::abs(n.z));
}
} // namespace

std::vector<unsigned> surface_probes(const Geometry& mesh, bool scanned, bool river,
                                     std::span<const RiverRock> cliffs,
                                     std::span<const assets::Rock> rocks, CliffProbes* cache) {
  // Conservative triangle/cell overlap. A missed thin wall is worse than
  // a slightly enlarged occluder. Work only on static opaque triangles.
  std::vector<unsigned> cells(std::size_t{128} * 128 * 64);
  const float scale = scanned ? 20.F : river ? 8.F : 2.F;
  auto grid = [scale](Vec3 p) { return p * scale + Vec3{64, 64, 32}; };
  auto raster = [&](const Vertex& v, Vec3 second, Vec3 third) {
    const Vec3 a = grid(v.position), b = grid(second), c = grid(third);
    const auto h = cross(b - a, c - a);
    if (dot(h, h) < 1.e-14F) {
      return;
    }
    const Vec3 n = unit(h);
    const auto packed =
        pack(v, dot(n, v.normal) < 0 ? n * -1.F : n, scanned, river || !cliffs.empty());
    const auto range = [](float p, float q, float r, int end) {
      return std::pair{int(std::clamp(std::floor(std::min({p, q, r})), 0.F, float(end))),
                       int(std::clamp(std::floor(std::max({p, q, r})) + 1, 0.F, float(end)))};
    };
    const auto [x0, x1] = range(a.x, b.x, c.x, 128);
    const auto [y0, y1] = range(a.y, b.y, c.y, 128);
    const auto [z0, z1] = range(a.z, b.z, c.z, 64);
    const auto ab = cross(n, b - a), bc = cross(n, c - b), ca = cross(n, a - c);
    for (int z = z0; z < z1; ++z) {
      for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
          Vec3 p{float(x) + .5F, float(y) + .5F, float(z) + .5F};
          if (std::abs(dot(n, p - a)) <= support(n) && dot(ab, p - a) >= -support(ab) &&
              dot(bc, p - b) >= -support(bc) && dot(ca, p - c) >= -support(ca)) {
            cells[(static_cast<std::size_t>(z) * 128 + static_cast<unsigned>(y)) * 128 +
                  static_cast<unsigned>(x)] = packed;
          }
        }
      }
    }
  };
  // The immutable cliff layout is shared between flights. Terrain edits
  // only need to rasterize the changing world. Keep the same overwrite
  // order as a fresh build and invalidate on a change of probe pitch.
  if (cache && cache->scale != scale) {
    for (const auto& item : cliffs) {
      const auto& stone = rocks[item.layer];
      const auto corners = stone.lod(2);
      const auto c = std::cos(item.yaw), s = std::sin(item.yaw);
      auto rotate = [=](Vec3 v) { return Vec3{c * v.x - s * v.y, s * v.x + c * v.y, v.z}; };
      auto point = [&](Vec3 p) {
        return item.center + rotate(p - stone.proxy.center) * item.scale;
      };
      Vertex v{};
      v.metal = static_cast<float>(item.layer);
      v.tangent[3] = 1;
      for (std::size_t i = 0; i + 2 < corners.size(); i += 3) {
        v.position = point(corners[i].position);
        v.normal = rotate(corners[i].normal);
        raster(v, point(corners[i + 1].position), point(corners[i + 2].position));
      }
    }
    cache->cells = cells;
    cache->scale = scale;
    std::ranges::fill(cells, 0U);
  }
  const auto& last = mesh.draws[mesh.caster_draws - 1];
  for (std::size_t i = 0; i + 2 < last.first + last.count; i += 3) {
    const auto& v = mesh.vertices[mesh.indices[i]];
    if (v.moving != 0) {
      continue;
    }
    raster(v, mesh.vertices[mesh.indices[i + 1]].position,
           mesh.vertices[mesh.indices[i + 2]].position);
  }
  if (cache) {
    for (std::size_t i = 0; i < cells.size(); ++i) {
      if (cache->cells[i] != 0) {
        cells[i] = cache->cells[i];
      }
    }
  }
  return cells;
}
} // namespace wind::render::detail
