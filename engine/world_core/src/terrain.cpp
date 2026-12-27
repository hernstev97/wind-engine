#include "model.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <variant>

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

// One meter per cell. A one-sample halo keeps shared edge normals identical.
constexpr int cells = 32;
constexpr std::size_t stride = cells + 3;
constexpr int cell_mm = 1000;
constexpr int extent = cells * cell_mm;
using Samples = std::array<int, stride * stride>;

detail::Point corner(std::uint32_t id) {
  return {(id & 1U) != 0 ? 0 : -extent, (id & 2U) != 0 ? 0 : -extent};
}

std::size_t index(int x, int y) {
  return static_cast<std::size_t>(y + 1) * stride + static_cast<std::size_t>(x + 1);
}

float smooth_weight(float t) {
  return t * t * (3.0F - 2.0F * t);
}

void sculpt(Samples& samples, detail::Point start, const detail::Brush& brush) {
  for (int y = -1; y <= cells + 1; ++y) {
    for (int x = -1; x <= cells + 1; ++x) {
      const auto dx = static_cast<float>(start.x + x * cell_mm - brush.center.x);
      const auto dy = static_cast<float>(start.y + y * cell_mm - brush.center.y);
      const float t = 1.0F - std::sqrt(dx * dx + dy * dy) / static_cast<float>(brush.radius);
      if (t <= 0.0F) {
        continue;
      }
      int& mm = samples[index(x, y)];
      const int delta =
          brush.water_level ? std::min(0, *brush.water_level + brush.delta - mm) : brush.delta;
      const float weight = brush.smooth ? smooth_weight(t) : t;
      mm = std::clamp(mm + static_cast<int>(std::lround(static_cast<float>(delta) * weight)),
                      -extent, extent);
    }
  }
}

bool on_path(float x, float y, const detail::Route& route) {
  const float radius = static_cast<float>(route.width) * 0.5F;
  for (std::size_t i = 1; i < route.points.size(); ++i) {
    const auto a = route.points[i - 1];
    const auto b = route.points[i];
    const auto vx = static_cast<float>(b.x - a.x);
    const auto vy = static_cast<float>(b.y - a.y);
    const float px = x - static_cast<float>(a.x);
    const float py = y - static_cast<float>(a.y);
    const float t = std::clamp((px * vx + py * vy) / (vx * vx + vy * vy), 0.0F, 1.0F);
    const float dx = px - vx * t;
    const float dy = py - vy * t;
    if (dx * dx + dy * dy <= radius * radius) {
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
    const auto a = widen(positions[i]);
    const auto ab = difference(widen(positions[j]), a);
    const auto ac = difference(widen(positions[k]), a);
    const auto p = cross(ray, ac);
    const double det = dot(ab, p);
    if (std::abs(det) < 1e-12) {
      continue;
    }
    const auto offset = difference(widen(origin), a);
    const auto q = cross(offset, ab);
    const double u = dot(offset, p) / det;
    const double v = dot(ray, q) / det;
    const double distance = dot(ac, q) / det;
    if (u >= 0.0 && v >= 0.0 && u + v <= 1.0 && distance >= 0.0 && distance <= closest) {
      closest = distance;
      const auto position =
          narrow({a.x + u * ab.x + v * ac.x, a.y + u * ab.y + v * ac.y, a.z + u * ab.z + v * ac.z});
      hit = Hit{position, narrow(normalized(cross(ab, ac))), static_cast<float>(distance), id,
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

Dirty dirty_chunks(const Edit& edit) {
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
    mark(brush->center, brush->center, brush->radius + cell_mm);
  } else if (const auto* route = std::get_if<Route>(&edit)) {
    for (std::size_t i = 1; i < route->points.size(); ++i) {
      mark(route->points[i - 1], route->points[i], (route->width + 1) / 2);
    }
  }
  return dirty;
}

std::shared_ptr<const TerrainChunkMesh> build_chunk(std::uint32_t id,
                                                    std::span<const Edit* const> edits) {
  Samples samples{};
  const auto start = corner(id);
  std::vector<const Route*> routes;
  for (const Edit* edit : edits) {
    if (!dirty_chunks(*edit).test(id)) {
      continue;
    }
    if (const auto* brush = std::get_if<Brush>(edit)) {
      sculpt(samples, start, *brush);
    } else if (const auto* route = std::get_if<Route>(edit)) {
      routes.push_back(route);
    }
  }
  auto mesh = std::make_shared<TerrainChunkMesh>();
  mesh->id = id;
  constexpr std::size_t side = cells + 1;
  mesh->positions.reserve(side * side);
  mesh->normals.reserve(mesh->positions.capacity());
  mesh->triangles.reserve(2 * (side - 1) * (side - 1));
  for (int y = 0; y <= cells; ++y) {
    for (int x = 0; x <= cells; ++x) {
      const int px = start.x + x * cell_mm;
      const int py = start.y + y * cell_mm;
      mesh->positions.push_back({meters(px), meters(py), meters(samples[index(x, y)])});
      const float nx = meters(samples[index(x - 1, y)] - samples[index(x + 1, y)]);
      const float ny = meters(samples[index(x, y - 1)] - samples[index(x, y + 1)]);
      mesh->normals.push_back(narrow(normalized({nx, ny, 2.0F * meters(cell_mm)})));
      if (x == cells || y == cells) {
        continue;
      }
      const auto first = static_cast<std::uint32_t>(mesh->positions.size() - 1);
      const auto north = first + cells + 1;
      const auto paved = [px, py](const Route* route) {
        return on_path(static_cast<float>(px) + 0.5F * cell_mm,
                       static_cast<float>(py) + 0.5F * cell_mm, *route);
      };
      const auto material = std::any_of(routes.begin(), routes.end(), paved) ? 2U : 1U;
      mesh->triangles.push_back({{first, first + 1, north + 1}, material});
      mesh->triangles.push_back({{first, north + 1, north}, material});
    }
  }
  return mesh;
}
} // namespace detail
} // namespace wind::world
