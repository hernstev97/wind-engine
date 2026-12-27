#include "model.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace wind::world {
namespace {

// A ray exactly on a shared vertex must not prefer the triangle whose
// single-precision determinant happened to round its distance down.
struct Wide {
  double x, y, z;
};

Wide widen(Vec3 point) {
  return {point.x, point.y, point.z};
}

Vec3 narrow(Wide point) {
  return {static_cast<float>(point.x), static_cast<float>(point.y), static_cast<float>(point.z)};
}

Wide difference(Wide a, Wide b) {
  return {a.x - b.x, a.y - b.y, a.z - b.z};
}

double dot(Wide a, Wide b) {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}

Wide cross(Wide a, Wide b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Wide normalized(Wide value) {
  const double length = std::sqrt(dot(value, value));
  if (!std::isfinite(length) || length == 0.0) {
    return {};
  }
  return {value.x / length, value.y / length, value.z / length};
}

constexpr int extent = 32000;

int spacing(detail::Generator generator) {
  return generator.version == 1 ? 1000 : 250;
}

detail::Point corner(std::uint32_t id) {
  return {(id & 1U) != 0 ? 0 : -extent, (id & 2U) != 0 ? 0 : -extent};
}

float smooth_weight(float t) {
  return t * t * (3.0F - 2.0F * t);
}

// Seeded value noise in world space. Chunk order and brush traversal never advance an RNG.
float noise(float x, float y, std::uint32_t seed) {
  const int ix = static_cast<int>(std::floor(x));
  const int iy = static_cast<int>(std::floor(y));
  const auto sample = [seed](int a, int b) {
    auto h = seed ^ (static_cast<std::uint32_t>(a) * 0x9e3779b9U) ^
             (static_cast<std::uint32_t>(b) * 0x85ebca6bU);
    h = (h ^ (h >> 16U)) * 0x7feb352dU;
    h = (h ^ (h >> 15U)) * 0x846ca68bU;
    return static_cast<float>((h ^ (h >> 16U)) & 65535U) / 32767.5F - 1.0F;
  };
  const float u = smooth_weight(x - static_cast<float>(ix));
  const float v = smooth_weight(y - static_cast<float>(iy));
  return std::lerp(std::lerp(sample(ix, iy), sample(ix + 1, iy), u),
                   std::lerp(sample(ix, iy + 1), sample(ix + 1, iy + 1), u), v);
}

float profile_weight(const detail::Brush& brush, float t, detail::Point p, std::uint32_t seed) {
  const auto fade = [&](float u) { return brush.smooth ? smooth_weight(u) : u; };
  if (brush.profile == detail::Profile::Crater) {
    const float rim = std::max(0.0F, 1.0F - std::abs(t - 0.22F) / 0.22F);
    return fade(std::max(0.0F, (t - 0.22F) / 0.78F)) - 0.18F * smooth_weight(rim);
  }
  const float weight = fade(t);
  if (brush.profile != detail::Profile::Ridge) {
    return weight;
  }
  const float x = detail::meters(p.x);
  const float y = detail::meters(p.y);
  const float ridges = 0.64F * noise(x * 0.31F, y * 0.31F, seed) +
                       0.26F * noise((x + y) * 0.51F, (y - x) * 0.51F, seed) +
                       0.10F * noise(x * 1.59F, y * 1.59F, seed);
  // Preserve the exact center, outer radius and sign of the authored displacement.
  return weight + 0.85F * weight * (1.0F - weight) * ridges;
}

float segment_distance_sq(float x, float y, detail::Point a, detail::Point b) {
  const auto vx = static_cast<float>(b.x - a.x);
  const auto vy = static_cast<float>(b.y - a.y);
  const float px = x - static_cast<float>(a.x);
  const float py = y - static_cast<float>(a.y);
  const float t = std::clamp((px * vx + py * vy) / (vx * vx + vy * vy), 0.0F, 1.0F);
  const float dx = px - vx * t;
  const float dy = py - vy * t;
  return dx * dx + dy * dy;
}

// The one-sample halo is sculpted with identical integer coordinates on both sides.
struct Patch {
  detail::Point start;
  int step;
  int cells = extent / step;
  std::size_t stride = static_cast<std::size_t>(cells + 3);
  std::vector<int> samples = std::vector<int>(stride * stride);

  [[nodiscard]] int& mm(int x, int y) {
    return samples[static_cast<std::size_t>(y + 1) * stride + static_cast<std::size_t>(x + 1)];
  }

  // Measure distance to the whole swept stroke before applying its falloff.
  // Retracing part of a drag cannot build frame-rate-dependent spikes.
  [[nodiscard]] std::vector<float> sweep(const detail::Brush& brush) const {
    if (brush.trail.empty()) {
      return {};
    }
    const float r = static_cast<float>(brush.radius);
    std::vector<float> nearest(samples.size(), r * r);
    auto a = brush.center;
    for (const auto b : brush.trail) {
      const auto lo = [&](int p, int q) {
        return std::max(-1, (std::min(p, q) - brush.radius) / step - 1);
      };
      const auto hi = [&](int p, int q) {
        return std::min(cells + 1, (std::max(p, q) + brush.radius) / step + 1);
      };
      for (int y = lo(a.y - start.y, b.y - start.y); y <= hi(a.y - start.y, b.y - start.y); ++y) {
        for (int x = lo(a.x - start.x, b.x - start.x); x <= hi(a.x - start.x, b.x - start.x); ++x) {
          auto& d =
              nearest[static_cast<std::size_t>(y + 1) * stride + static_cast<std::size_t>(x + 1)];
          d = std::min(d, segment_distance_sq(static_cast<float>(start.x + x * step),
                                              static_cast<float>(start.y + y * step), a, b));
        }
      }
      a = b;
    }
    return nearest;
  }

  void sculpt(const detail::Brush& brush, std::uint32_t seed) {
    const auto trail = sweep(brush);
    for (int y = -1; y <= cells + 1; ++y) {
      const int py = start.y + y * step;
      if (trail.empty() && std::abs(py - brush.center.y) >= brush.radius) {
        continue;
      }
      for (int x = -1; x <= cells + 1; ++x) {
        const int px = start.x + x * step;
        const auto dx = static_cast<float>(px - brush.center.x);
        const auto dy = static_cast<float>(py - brush.center.y);
        const float d =
            trail.empty()
                ? dx * dx + dy * dy
                : trail[static_cast<std::size_t>(y + 1) * stride + static_cast<std::size_t>(x + 1)];
        const float t = 1.0F - std::sqrt(d) / static_cast<float>(brush.radius);
        if (t <= 0.0F) {
          continue;
        }
        int& z = mm(x, y);
        const int delta =
            brush.water_level ? std::min(0, *brush.water_level + brush.delta - z) : brush.delta;
        const float weight = profile_weight(brush, t, {px, py}, seed);
        z = std::clamp(z + static_cast<int>(std::lround(static_cast<float>(delta) * weight)),
                       -extent, extent);
      }
    }
  }
};

bool on_path(float x, float y, const detail::Route& route) {
  const float radius = static_cast<float>(route.width) * 0.5F;
  for (std::size_t i = 1; i < route.points.size(); ++i) {
    const auto a = route.points[i - 1];
    const auto b = route.points[i];
    if (segment_distance_sq(x, y, a, b) <= radius * radius) {
      return true;
    }
  }
  return false;
}

} // namespace

std::optional<Hit> TerrainChunkMesh::raycast(Vec3 origin, Vec3 direction,
                                             float max_distance) const noexcept {
  const auto ray = normalized(widen(direction));
  if (!std::isfinite(max_distance) || max_distance < 0.0F || dot(ray, ray) == 0.0) {
    return {};
  }
  double closest = max_distance;
  std::optional<Hit> hit;
  for (const auto& face : triangles) {
    const auto [i, j, k] = face.indices;
    if (std::max({i, j, k}) >= positions.size()) {
      continue;
    }
    // Signed edge functions in ray space. Reversing a common edge negates the
    // exact same products, unlike independently rounded u + v <= 1 tests.
    const auto a = difference(widen(positions[i]), widen(origin));
    const auto b = difference(widen(positions[j]), widen(origin));
    const auto c = difference(widen(positions[k]), widen(origin));
    const double wa = dot(cross(b, c), ray);
    const double wb = dot(cross(c, a), ray);
    const double wc = dot(cross(a, b), ray);
    const double det = wa + wb + wc;
    constexpr double roundoff = 16.0 * std::numeric_limits<double>::epsilon();
    const double tolerance = roundoff * std::abs(det);
    if ((std::min({wa, wb, wc}) < -tolerance && std::max({wa, wb, wc}) > tolerance) ||
        std::abs(det) < 1e-12) {
      continue;
    }
    const auto ab = difference(b, a);
    const auto ac = difference(c, a);
    const auto normal = cross(ab, ac);
    const double divisor = dot(normal, ray);
    if (std::abs(divisor) < 1e-12) {
      continue;
    }
    const double distance = dot(normal, a) / divisor;
    if (distance >= 0.0 && distance <= closest) {
      closest = distance;
      const auto base = widen(positions[i]);
      const double u = wb / det;
      const double v = wc / det;
      const auto position = narrow({base.x + u * ab.x + v * ac.x, base.y + u * ab.y + v * ac.y,
                                    base.z + u * ab.z + v * ac.z});
      hit = Hit{position, narrow(normalized(normal)), static_cast<float>(distance), id,
                face.material_id};
    }
  }
  return hit;
}

std::optional<Hit> Snapshot::raycast(Vec3 origin, Vec3 direction,
                                     float max_distance) const noexcept {
  std::optional<Hit> closest;
  for (const auto& chunk : chunks) {
    if (chunk) {
      if (const auto hit = chunk->raycast(origin, direction, max_distance)) {
        closest = hit;
        max_distance = hit->distance;
      }
    }
  }
  return closest;
}

std::optional<Hit> Snapshot::surface_below(Vec3 origin, float max_distance) const noexcept {
  return raycast(origin, {0.0F, 0.0F, -1.0F}, max_distance);
}

namespace detail {

Dirty dirty_chunks(const Edit& edit, Generator generator) {
  Dirty dirty;
  const auto mark = [&dirty](Point a, Point b, int margin) {
    for (std::uint32_t i = 0; i < dirty.size(); ++i) {
      const Point start = corner(i);
      if (std::max(a.x, b.x) + margin >= start.x &&
          std::min(a.x, b.x) - margin <= start.x + extent &&
          std::max(a.y, b.y) + margin >= start.y &&
          std::min(a.y, b.y) - margin <= start.y + extent) {
        dirty.set(i);
      }
    }
  };
  if (const auto* brush = std::get_if<Brush>(&edit)) {
    auto previous = brush->center;
    mark(previous, previous, brush->radius + spacing(generator));
    for (const auto next : brush->trail) {
      mark(previous, next, brush->radius + spacing(generator));
      previous = next;
    }
  } else if (const auto* change = std::get_if<WaterLevel>(&edit)) {
    mark(change->center, change->center, change->radius + spacing(generator));
  } else if (const auto* route = std::get_if<Route>(&edit)) {
    for (std::size_t i = 1; i < route->points.size(); ++i) {
      mark(route->points[i - 1], route->points[i], (route->width + 1) / 2);
    }
  }
  return dirty;
}

std::shared_ptr<TerrainChunkMesh> build_chunk(std::uint32_t id, std::span<const Edit* const> edits,
                                              Generator generator) {
  const auto start = corner(id);
  const int cell_mm = spacing(generator);
  Patch patch{start, cell_mm};
  const int cells = patch.cells;
  std::vector<const Route*> routes;
  for (const Edit* edit : edits) {
    if (!dirty_chunks(*edit, generator).test(id)) {
      continue;
    }
    if (const auto* brush = std::get_if<Brush>(edit)) {
      patch.sculpt(*brush, generator.seed);
    } else if (const auto* route = std::get_if<Route>(edit)) {
      routes.push_back(route);
    }
  }
  auto mesh = std::make_shared<TerrainChunkMesh>();
  mesh->id = id;
  const auto side = static_cast<std::size_t>(cells) + 1;
  mesh->positions.reserve(side * side);
  mesh->normals.reserve(mesh->positions.capacity());
  mesh->triangles.reserve(2 * (side - 1) * (side - 1));
  for (int y = 0; y <= cells; ++y) {
    for (int x = 0; x <= cells; ++x) {
      const int px = start.x + x * cell_mm;
      const int py = start.y + y * cell_mm;
      mesh->positions.push_back({meters(px), meters(py), meters(patch.mm(x, y))});
      const float nx = meters(patch.mm(x - 1, y) - patch.mm(x + 1, y));
      const float ny = meters(patch.mm(x, y - 1) - patch.mm(x, y + 1));
      mesh->normals.push_back(narrow(normalized({nx, ny, 2.0F * meters(cell_mm)})));
      if (x == cells || y == cells) {
        continue;
      }
      const auto first = static_cast<std::uint32_t>(mesh->positions.size() - 1);
      const auto north = first + static_cast<std::uint32_t>(side);
      const auto paved = [px, py, cell_mm](const Route* route) {
        return on_path(static_cast<float>(px) + 0.5F * static_cast<float>(cell_mm),
                       static_cast<float>(py) + 0.5F * static_cast<float>(cell_mm), *route);
      };
      const auto material = std::any_of(routes.begin(), routes.end(), paved) ? 2U : 1U;
      mesh->triangles.push_back({{first, first + 1, north + 1}, material});
      mesh->triangles.push_back({{first, north + 1, north}, material});
    }
  }
  mesh->shore.resize(mesh->positions.size());
  return mesh;
}
} // namespace detail
} // namespace wind::world
