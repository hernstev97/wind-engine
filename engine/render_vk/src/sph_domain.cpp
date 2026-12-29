#include "error.hpp"
#include "sph.hpp"

#include <algorithm>
#include <numeric>

namespace wind::render::detail {
nature::WaterGrid surface_grid(const Frame& frame) {
  auto g = frame.overwash->grid;
  if (frame.water_tier != WaterTier::off) {
    // Refine each triangle without moving the first or last sample.
    g.columns = 3 * g.columns - 2;
    g.rows = 3 * g.rows - 2;
    g.cell_m /= 3;
    g.origin_m.x += g.cell_m;
    g.origin_m.y += g.cell_m;
  }
  return g;
}

namespace {
using Cell = SphDomain::Cell;
void rasterize(std::vector<Cell>& map, const Geometry& scene, const Frame& frame) {
  const auto grid = surface_grid(frame);
  const auto n = static_cast<int>(grid.columns);
  const auto vertex = [&](std::uint32_t i) {
    const auto v = scene.vertices[i].position;
    return Vec3{static_cast<float>((v.x - grid.origin_m.x) / grid.cell_m - .5),
                static_cast<float>((v.y - grid.origin_m.y) / grid.cell_m - .5),
                static_cast<float>(v.z - frame.overwash->datum_m)};
  };
  const auto& last = scene.draws[scene.caster_draws - 1];
  for (std::uint32_t i = 0; i < last.first + last.count; i += 3) {
    const auto a = scene.indices[i], b = scene.indices[i + 1], c = scene.indices[i + 2];
    const auto id = scene.vertices[a].object_id;
    if (id != terrain_id && id != rock_id &&
        !std::ranges::any_of(frame.snapshot.placements, [id](const auto& item) {
          return (item.prefab == "rock" || item.prefab == "boulder_01") && object_id(item) == id;
        })) {
      continue;
    }
    const auto x = vertex(a), y = vertex(b), z = vertex(c);
    const auto u = y - x, v = z - x;
    const auto normal = cross(u, v);
    if (std::abs(normal.z) < 1e-8F) {
      continue;
    }
    const auto lo = [](float f) { return std::max(0, static_cast<int>(std::floor(f))); };
    const auto hi = [n](float f) { return std::min(n - 1, static_cast<int>(std::ceil(f))); };
    for (int j = lo(std::min({x.y, y.y, z.y})); j <= hi(std::max({x.y, y.y, z.y})); ++j) {
      for (int k = lo(std::min({x.x, y.x, z.x})); k <= hi(std::max({x.x, y.x, z.x})); ++k) {
        const auto d = Vec3{static_cast<float>(k), static_cast<float>(j), 0} - x;
        const float s = cross(d, v).z / normal.z, t = cross(u, d).z / normal.z;
        if (std::min({s, t, 1 - s - t}) >= -.0001F) {
          auto& h =
              map[static_cast<std::size_t>(j) * grid.columns + static_cast<std::size_t>(k)][0];
          h = std::max(h, x.z + u.z * s + v.z * t);
        }
      }
    }
  }
}

// Narrow-band signed Euclidean distance to the continuous contour of each
// cut triangle. Lower shelves remain mobile bed, even at the same XY.
void distance_field(std::vector<Cell>& map, std::size_t n, float dx, float sill, float downstream) {
  // A walkable lower bank may lie below the upstream free surface.
  // Change only the contour, retaining the actual bed heights and slopes.
  const auto contour_offset = [&](std::size_t i) {
    // Let the jet leave the lip before imposing the tailwater contour.
    // Blend over the first tenth of the channel downstream of the step.
    const float ramp = std::clamp((float(i % n) / float(n) - .5F) * 10.F, 0.F, 1.F);
    return map[i][0] - std::lerp(sill, downstream, ramp);
  };
  for (std::size_t i = 0; i < map.size(); ++i) {
    if (!(std::abs(map[i][0]) <= 1024)) {
      fail(2, "INVALID_OVERWASH", "Patch extends beyond terrain");
    }
    const auto x = i % n, y = i / n;
    map[i][1] = (map[x + 1 < n ? i + 1 : i][0] - map[x ? i - 1 : i][0]) / (2 * dx);
    map[i][2] = (map[y + 1 < n ? i + n : i][0] - map[y ? i - n : i][0]) / (2 * dx);
    map[i][3] = 36;
  }
  const auto point = [&](std::size_t i) {
    const auto row = i / n;
    return Vec3{static_cast<float>(i % n), static_cast<float>(row), contour_offset(i)};
  };
  const auto cut = [&](Vec3 a, Vec3 b, Vec3 c) {
    std::array<Vec3, 2> hits{};
    std::size_t size = 0;
    for (const auto end : {b, c, a}) {
      if ((a.z > 0) != (end.z > 0)) {
        hits[size++] = a + (end - a) * (a.z / (a.z - end.z));
      }
      a = end;
    }
    if (!size) {
      return;
    }
    const auto axis = hits[1] - hits[0];
    const auto start = static_cast<int>(hits[0].x), row = static_cast<int>(hits[0].y);
    for (int y = std::max(row - 6, 0); y <= std::min(row + 7, static_cast<int>(n) - 1); ++y) {
      for (int x = std::max(start - 6, 0); x <= std::min(start + 7, static_cast<int>(n) - 1); ++x) {
        const auto d = Vec3{static_cast<float>(x), static_cast<float>(y), 0} - hits[0];
        const auto delta =
            d - axis * std::clamp(dot(d, axis) / std::max(1e-10F, dot(axis, axis)), 0.F, 1.F);
        auto& dist = map[static_cast<std::size_t>(y) * n + static_cast<std::size_t>(x)][3];
        dist = std::min(dist, dot(delta, delta));
      }
    }
  };
  for (std::size_t i = n + 1; i < map.size(); ++i) {
    if (i % n) {
      cut(point(i - n - 1), point(i - n), point(i));
      cut(point(i - n - 1), point(i), point(i - 1));
    }
  }
  for (std::size_t i = 0; i < map.size(); ++i) {
    map[i][3] = std::sqrt(map[i][3]) * (contour_offset(i) > 0 ? -dx : dx);
  }
}
} // namespace

SphDomain rasterize_water(const Frame& frame, const Geometry& scene) {
  SphDomain data;
  const auto grid = surface_grid(frame);
  const auto n = grid.columns;
  const auto dx = static_cast<float>(grid.cell_m);
  data.ground.resize(n * n, Cell{-1e6F, 0, 0, 0});
  rasterize(data.ground, scene, frame);
  distance_field(data.ground, n, dx, frame.water_sill_m,
                 frame.downstream_sill_m.value_or(frame.water_sill_m));
  const auto& initial = *frame.overwash;
  // Stratified volume quantiles. Each ID carries exactly the same volume,
  // even when the last quantile of a row falls in another column.
  std::vector<double> cumulative;
  double volume = 0;
  for (const auto& c : initial.cells) {
    double depth = c.depth;
    if (depth > 0 && !scene.solids.empty()) {
      // Clip the initial volume in the same frame as the render mesh. The convex
      // proxy rejects clear columns. Refine the contact against the rasterized
      // triangle envelope to preserve hollows below the support planes.
      const auto i = cumulative.size(), x = i % initial.grid.columns, y = i / initial.grid.columns;
      const Vec3 head{float(grid.origin_m.x + (3 * double(x) + .5) * grid.cell_m),
                      float(grid.origin_m.y + (3 * double(y) + .5) * grid.cell_m),
                      float(c.bed + depth + initial.datum_m)};
      for (const auto& solid : scene.solids) {
        const auto& a = solid.instance;
        auto p = (head - a.center) * (1 / a.scale);
        if (dot(p, p) > solid.proxy.radius * solid.proxy.radius) {
          continue;
        }
        const auto cs = std::cos(a.yaw), sn = std::sin(a.yaw);
        const auto local = solid.proxy.center + Vec3{cs * p.x + sn * p.y, cs * p.y - sn * p.x, p.z};
        if (solid.proxy.distance(local) <= 0) {
          depth = std::clamp(c.bed + depth - data.ground[3 * (y * n + x)][0], 0., depth);
          break;
        }
      }
    }
    volume += depth * initial.grid.cell_m * initial.grid.cell_m;
    cumulative.push_back(volume);
  }
  const auto count = static_cast<std::uint32_t>(frame.water_tier);
  if (!(volume > 0 && volume < 200)) {
    fail(2, "INVALID_OVERWASH", "Unsupported patch volume");
  }
  data.volume = static_cast<float>(volume / count);
  data.seeds.reserve(count);
  const auto cols = initial.grid.columns;
  std::size_t k = 0;
  for (std::uint32_t i = 0; i < count; ++i) {
    const double target = (i + .5) * volume / count;
    while (cumulative[k] <= target) {
      ++k;
    }
    const auto jitter = [](std::uint32_t phase) {
      return static_cast<float>(phase) * 0x1p-32F - .5F;
    };
    const float cell = 3 * dx;
    const float x = cell * (static_cast<float>(k % cols) + jitter(i * 3242174889U));
    const auto row = k / cols;
    const float y = cell * (static_cast<float>(row) + jitter(i * 2447445414U));
    const float limit = static_cast<float>(n - 1) * dx;
    data.seeds.push_back({std::clamp(x, 0.F, limit), std::clamp(y, 0.F, limit)});
  }
  return data;
}
} // namespace wind::render::detail
