#include "geometry.hpp"
#include "surface.hpp"

#include <array>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

namespace wind::placement {
namespace {

using detail::finite;
using detail::Point;
using detail::wide;
using Polygon = std::vector<Point>;
constexpr nature::Status unsupported{nature::Error::invalid_input,
                                     "Strip folds, leaves the terrain or hits a ceiling"};
constexpr double area_epsilon = 1e-14; // m^2, below world vertex precision

double side(Point a, Point b, Point p) {
  return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
}

double twice_area(const Polygon& polygon) {
  double area = 0;
  for (std::size_t i = 2; i < polygon.size(); ++i) {
    area += side(polygon.front(), polygon[i - 1], polygon[i]);
  }
  return area;
}

// Clip a convex polygon by an affine half-space. All new points stay on the
// original terrain face, including those in the middle of a steep cross slope.
template <typename Distance> Polygon clip(const Polygon& polygon, Distance distance) {
  Polygon result;
  if (polygon.empty()) {
    return result;
  }
  result.reserve(polygon.size() + 1);
  Point a = polygon.back();
  double da = distance(a);
  for (const auto b : polygon) {
    const double db = distance(b);
    if ((da < 0 && db > 0) || (da > 0 && db < 0)) {
      result.push_back(a + (b - a) * (da / (da - db)));
    }
    if (db >= 0) {
      result.push_back(b);
    }
    a = b;
    da = db;
  }
  return result;
}

struct Box {
  double min_x, max_x, min_y, max_y;
  explicit Box(std::span<const Point> vertices)
      : min_x(vertices.front().x), max_x(min_x), min_y(vertices.front().y), max_y(min_y) {
    for (const auto v : vertices) {
      min_x = std::min(min_x, v.x);
      max_x = std::max(max_x, v.x);
      min_y = std::min(min_y, v.y);
      max_y = std::max(max_y, v.y);
    }
  }
  [[nodiscard]] bool overlaps(Box other) const {
    return min_x < other.max_x && max_x > other.min_x && min_y < other.max_y && max_y > other.min_y;
  }
};

struct Face {
  std::array<Point, 3> vertices;
  Point normal;
  Box bounds;
};

bool collect_faces(const world::Snapshot& scene, std::vector<Face>& faces) {
  for (const auto& chunk : scene.chunks) {
    if (!chunk) {
      continue;
    }
    for (const auto& triangle : chunk->triangles) {
      const auto [i, j, k] = triangle.indices;
      const auto& p = chunk->positions;
      if (std::max({i, j, k}) >= p.size() || !finite(p[i]) || !finite(p[j]) || !finite(p[k])) {
        return false;
      }
      std::array vertices{wide(p[i]), wide(p[j]), wide(p[k])};
      const auto a = vertices[1] - vertices[0];
      const auto b = vertices[2] - vertices[0];
      const Point n{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
      if (std::abs(n.z) < 1e-12) {
        continue; // parallel to the projection ray
      }
      if (n.z < 0) {
        std::swap(vertices[1], vertices[2]);
      }
      faces.push_back({vertices, n * (1 / std::hypot(length_xy(n), n.z)), Box(vertices)});
    }
  }
  return true;
}

struct Patch {
  Polygon vertices;
  Point normal;
};

// Remove the part covered by a nearer triangle. Split only along real polygon
// boundaries, so partial overhangs never create diagonal ramps to the lower floor.
void subtract(Polygon polygon, const Polygon& cover, std::vector<Polygon>& visible) {
  Point a = cover.back();
  for (const auto b : cover) {
    auto outside = clip(polygon, [&](Point p) { return side(b, a, p); });
    if (twice_area(outside) > area_epsilon) {
      visible.push_back(std::move(outside));
    }
    polygon = clip(polygon, [&](Point p) { return side(a, b, p); });
    if (twice_area(polygon) <= area_epsilon) {
      return;
    }
    a = b;
  }
}

void remove_cover(std::vector<Polygon>& pieces, const Polygon& cover) {
  std::vector<Polygon> remaining;
  for (auto& piece : pieces) {
    subtract(std::move(piece), cover, remaining);
  }
  pieces = std::move(remaining);
}

// A shared edge is not an overlap. Test the separating axes of both convex footprints.
bool separated(const Polygon& a, const Polygon& b) {
  auto previous = a.back();
  for (const auto current : a) {
    if (std::ranges::none_of(b,
                             [&](Point p) { return side(previous, current, p) > area_epsilon; })) {
      return true;
    }
    previous = current;
  }
  return false;
}

std::vector<Patch> project(const Polygon& cell, std::span<const Face> faces, PathOptions options) {
  const Box bounds(cell);
  std::vector<Patch> candidates;
  for (const auto& face : faces) {
    if (!bounds.overlaps(face.bounds)) {
      continue;
    }
    Polygon polygon(face.vertices.begin(), face.vertices.end());
    Point a = cell.back();
    for (const auto b : cell) {
      polygon = clip(polygon, [&](Point p) { return side(a, b, p); });
      a = b;
    }
    polygon = clip(polygon, [&](Point p) { return options.origin_z_m - p.z; });
    polygon = clip(polygon, [&](Point p) { return p.z - options.origin_z_m + options.max_drop_m; });
    if (twice_area(polygon) > area_epsilon) {
      candidates.push_back({std::move(polygon), face.normal});
    }
  }

  std::vector<Patch> result;
  for (const auto& patch : candidates) {
    const auto n = patch.normal;
    const auto above = [&](Point p) {
      const auto d = p - patch.vertices.front();
      return (dot_xy(n, d) + n.z * d.z) * (n.z > 0 ? 1 : -1);
    };
    const Box footprint(patch.vertices);
    std::vector<Polygon> pieces{patch.vertices};
    for (const auto& other : candidates) {
      if (&patch == &other || !footprint.overlaps(Box(other.vertices)) ||
          std::ranges::none_of(other.vertices, [&](Point p) { return above(p) > 1e-12; })) {
        continue;
      }
      const auto cover = clip(other.vertices, above);
      if (twice_area(cover) > area_epsilon && !separated(patch.vertices, cover) &&
          !separated(cover, patch.vertices)) {
        remove_cover(pieces, cover);
      }
    }
    for (auto& piece : pieces) {
      result.push_back({std::move(piece), n});
    }
  }
  return result;
}

struct Section {
  Point right, left;
  [[nodiscard]] double before(Point p) const {
    return side(right, left, p);
  }
};

Section section(const PathSample& sample) {
  const auto p = wide(sample.position_m);
  const auto t = wide(sample.tangent);
  const auto offset = Point{-t.y, t.x} * (sample.width_mm / (2000.0 * length_xy(t)));
  return {p - offset, p + offset};
}

struct Cell {
  Section start, finish;
  [[nodiscard]] Polygon footprint() const {
    return {start.right, finish.right, finish.left, start.left};
  }
  [[nodiscard]] Section at(double t) const {
    if (t == 0 || t == 1) {
      return t == 0 ? start : finish;
    }
    return {start.right + (finish.right - start.right) * t,
            start.left + (finish.left - start.left) * t};
  }
};

struct Interval {
  double begin{}, end{};
};

bool inside_disk(const Polygon& polygon, const world::Lake& lake, double guard_m = 0) {
  if (twice_area(polygon) <= area_epsilon) {
    return false;
  }
  const Point center = wide(lake.center);
  const double r = lake.radius + guard_m;
  bool contains_center = true;
  Point a = polygon.back();
  for (const auto b : polygon) {
    if (segment_distance_sq(a, b, center) < r * r) {
      return true;
    }
    contains_center = contains_center && side(a, b, center) >= 0;
    a = b;
  }
  return contains_center;
}

// Wet bed on one triangle is convex (face, water half-space and disk). Its
// projection onto the ordered cross sections is one interval. Bisect outward
// to keep the entire road width dry, including lakes narrower than one sample.
void flood_intervals(const Cell& cell, const Polygon& polygon, const world::Lake& lake,
                     std::vector<Interval>& wet) {
  if (std::ranges::none_of(polygon, [&](Point p) { return p.z < lake.center.z; })) {
    return;
  }
  const auto bed = clip(polygon, [&](Point p) { return lake.center.z - p.z; });
  if (!inside_disk(bed, lake)) {
    return;
  }
  const auto boundary = [&](bool entry) {
    double lo = 0;
    double hi = 1;
    // At world scale a vertex rounded to float can move a few micrometres.
    // Pad only proven intersections, so a tangential dry touch stays dry.
    constexpr double guard_m = 0.000004;
    for (int i = 0; i < 24; ++i) {
      const double mid = (lo + hi) * 0.5;
      const auto cut = cell.at(mid);
      const auto part = clip(bed, [&](Point p) { return entry ? cut.before(p) : -cut.before(p); });
      if (inside_disk(part, lake, guard_m) == entry) {
        hi = mid;
      } else {
        lo = mid;
      }
    }
    return entry ? lo : hi;
  };
  wet.push_back({boundary(true), boundary(false)});
}

void emit(PathStripMesh& mesh, const Polygon& dry, Point normal) {
  // Clipping and float conversion can collapse a fan triangle to an edge.
  // Emit vertices only when a positive-area triangle actually references them.
  const auto append = [&](world::Vec3 p) {
    if (mesh.positions_m.size() >= std::numeric_limits<std::uint32_t>::max()) {
      throw std::length_error("Strip index capacity");
    }
    mesh.positions_m.push_back(p);
    mesh.normals.push_back(normal.narrow());
    return static_cast<std::uint32_t>(mesh.positions_m.size() - 1);
  };
  const auto base = mesh.positions_m.size();
  for (std::size_t i = 2; i < dry.size(); ++i) {
    const auto a = dry.front().narrow();
    const auto b = dry[i - 1].narrow();
    const auto c = dry[i].narrow();
    if (side(wide(a), wide(b), wide(c)) <= 0) {
      continue;
    }
    if (mesh.positions_m.size() == base) {
      append(a);
    }
    if (mesh.positions_m.back() != b) {
      append(b);
    }
    const auto end = append(c);
    mesh.triangles.push_back({static_cast<std::uint32_t>(base), end - 1, end});
  }
}

bool cross_water(const world::Snapshot& scene, PathOptions options, const Cell& cell,
                 const PathSample& start, const PathSample& finish, Interval wet,
                 std::vector<BridgeSpan>& spans) {
  const auto ground = [&](double t) -> std::optional<world::Vec3> {
    if (t == 0 || t == 1) {
      return t == 0 ? start.position_m : finish.position_m;
    }
    const auto row = cell.at(t);
    auto origin = ((row.right + row.left) * 0.5).narrow();
    origin.z = options.origin_z_m;
    if (const auto hit = scene.surface_below(origin, options.max_drop_m)) {
      return hit->position;
    }
    return {};
  };
  const auto a = ground(wet.begin);
  const auto b = ground(wet.end);
  if (!a || !b) {
    return false;
  }
  const double begin = std::lerp(start.arc_mm, finish.arc_mm, wet.begin);
  const double end = std::lerp(start.arc_mm, finish.arc_mm, wet.end);
  if (!spans.empty() && begin <= spans.back().end_mm + 1e-8) {
    spans.back().end_mm = end;
    spans.back().end_m = *b;
  } else {
    spans.push_back({begin, end, *a, *b});
  }
  return true;
}

} // namespace

nature::Status PathSpline::build_strip(const world::Snapshot& scene, PathOptions options) {
  const auto samples = this->samples();
  const double radius = samples.front().width_mm / 2000.0;
  std::vector<std::vector<Polygon>> paved(samples.size());
  std::vector<Face> faces;
  if (!collect_faces(scene, faces)) {
    return {nature::Error::invalid_input, "Invalid terrain triangle"};
  }
  std::vector<Interval> wet;
  for (std::size_t i = 1; i < samples.size(); ++i) {
    const Cell cell{section(samples[i - 1]), section(samples[i])};
    const Polygon quad = cell.footprint();
    for (std::size_t j = 0; j < 4; ++j) {
      if (side(quad[j], quad[(j + 1) % 4], quad[(j + 2) % 4]) <= 0) {
        return unsupported;
      }
    }
    const auto patches = project(quad, faces, options);
    double covered = 0;
    wet.clear();
    for (const auto& patch : patches) {
      if (patch.normal.z <= 0) {
        return unsupported;
      }
      covered += twice_area(patch.vertices);
      for (const auto& lake : scene.lakes) {
        flood_intervals(cell, patch.vertices, lake, wet);
      }
    }
    if (std::abs(covered - twice_area(quad)) > 1e-10) {
      return unsupported;
    }

    // Reuse the centre-line hierarchy to find earlier, nonadjacent dry pavement.
    // A looping path should paint each terrain triangle only once at junctions.
    const Box bounds(quad);
    std::vector<const Polygon*> overlaps;
    const auto visit = [&](const auto& self, std::size_t index) -> void {
      const auto& node = nodes_[index];
      if (node.first + 2 >= i || node.x_max + radius < bounds.min_x ||
          node.x_min - radius > bounds.max_x || node.y_max + radius < bounds.min_y ||
          node.y_min - radius > bounds.max_y) {
        return;
      }
      if (node.right != 0) {
        self(self, index + 1);
        self(self, node.right);
        return;
      }
      for (std::size_t j = node.first + 1; j <= node.last && j + 1 < i; ++j) {
        for (const auto& cover : paved[j]) {
          if (bounds.overlaps(Box(cover)) && !separated(quad, cover) && !separated(cover, quad)) {
            overlaps.push_back(&cover);
          }
        }
      }
    };
    visit(visit, 0);
    const auto pave = [&](double a, double b) {
      if (a >= b) {
        return;
      }
      const Cell interval{cell.at(a), cell.at(b)};
      for (const auto& patch : patches) {
        if (wet.empty() && overlaps.empty()) {
          emit(strip_, patch.vertices, patch.normal);
          continue;
        }
        auto dry = clip(patch.vertices, [&](Point p) { return -interval.start.before(p); });
        dry = clip(dry, [&](Point p) { return interval.finish.before(p); });
        if (twice_area(dry) <= area_epsilon) {
          continue;
        }
        std::vector<Polygon> visible;
        visible.push_back(std::move(dry));
        for (const auto* cover : overlaps) {
          remove_cover(visible, *cover);
        }
        for (const auto& piece : visible) {
          emit(strip_, piece, patch.normal);
        }
      }
      paved[i].push_back(interval.footprint());
    };
    std::ranges::sort(wet, {}, &Interval::begin);
    double last = 0;
    for (std::size_t j = 0; j < wet.size();) {
      auto interval = wet[j++];
      while (j < wet.size() && wet[j].begin <= interval.end) {
        interval.end = std::max(interval.end, wet[j++].end);
      }
      pave(last, interval.begin);
      if (!cross_water(scene, options, cell, samples[i - 1], samples[i], interval, crossings_)) {
        return unsupported;
      }
      last = interval.end;
    }
    pave(last, 1);
  }
  return {};
}

} // namespace wind::placement
