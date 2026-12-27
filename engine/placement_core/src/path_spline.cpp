#include "geometry.hpp"
#include "surface.hpp"

#include <array>
#include <limits>
#include <memory>
#include <utility>

namespace wind::placement {
namespace {

using detail::Point;
using nature::Error;
using nature::Status;
constexpr std::size_t max_controls = 128;
constexpr std::size_t max_samples = 65536;
constexpr int limit_mm = 32000;
constexpr Status invalid{Error::invalid_input, "Invalid path, water or projection parameters"};

Point metres(PathPoint p) {
  return {p.x_mm / 1000.0, p.y_mm / 1000.0};
}

// Centripetal Catmull-Rom as a cubic Bezier. Unevenly spaced controls use square-root
// chord knots. Extrapolate the end chords instead of inserting zero-length intervals.
struct Cubic {
  Point a, b, c, d;

  [[nodiscard]] Point position(double t) const {
    const double s = 1 - t;
    return a * (s * s * s) + b * (3 * s * s * t) + c * (3 * s * t * t) + d * (t * t * t);
  }
  [[nodiscard]] Point tangent(double t) const {
    const double s = 1 - t;
    return (b - a) * (s * s) + (c - b) * (2 * s * t) + (d - c) * (t * t);
  }
};

Cubic segment(std::span<const PathPoint> controls, std::size_t i) {
  const auto a = metres(controls[i]);
  const auto b = metres(controls[i + 1]);
  const auto previous = i == 0 ? a * 2 - b : metres(controls[i - 1]);
  const auto next = i + 2 == controls.size() ? b * 2 - a : metres(controls[i + 2]);
  const double h = std::sqrt(length_xy(b - a));
  const auto handle = [h](Point before, Point middle, Point after) {
    const double l = std::sqrt(length_xy(middle - before));
    const double r = std::sqrt(length_xy(after - middle));
    return ((middle - before) * (r / l) + (after - middle) * (l / r)) * (h / (3 * (l + r)));
  };
  return {a, a + handle(previous, a, b), b - handle(a, b, next), b};
}

struct Knot {
  double t{}, arc_m{};
};

// Bound each cubic by its Bezier control hull, expanded by the full lateral
// reach of the strip. Keep the original triangle order, overhangs and exact
// vertex data for all vertical queries, including shared-edge tie breaks.
bool corridor(const world::Snapshot& source, std::span<const PathPoint> controls, int width_mm,
              world::Snapshot& local) {
  double xmin = 32, xmax = -32, ymin = 32, ymax = -32;
  const double margin = width_mm / 2000.0 + 1e-5;
  for (std::size_t i = 1; i < controls.size(); ++i) {
    const auto c = segment(controls, i - 1);
    for (const auto p : {c.a, c.b, c.c, c.d}) {
      xmin = std::min(xmin, p.x - margin);
      ymin = std::min(ymin, p.y - margin);
      xmax = std::max(xmax, p.x + margin);
      ymax = std::max(ymax, p.y + margin);
    }
  }
  local.lakes = source.lakes;
  for (std::size_t i = 0; i < source.chunks.size(); ++i) {
    const auto& chunk = source.chunks[i];
    if (!chunk || chunk->triangles.size() < 4096) {
      local.chunks[i] = chunk;
      continue;
    }
    const auto& p = chunk->positions;
    auto part = std::make_shared<world::TerrainChunkMesh>();
    part->id = chunk->id;
    for (const auto& face : chunk->triangles) {
      const auto [a, b, c] = face.indices;
      if (std::max({a, b, c}) >= p.size() || !detail::finite(p[a]) || !detail::finite(p[b]) ||
          !detail::finite(p[c])) {
        return false;
      }
      if (std::min({p[a].x, p[b].x, p[c].x}) <= xmax &&
          std::max({p[a].x, p[b].x, p[c].x}) >= xmin &&
          std::min({p[a].y, p[b].y, p[c].y}) <= ymax &&
          std::max({p[a].y, p[b].y, p[c].y}) >= ymin) {
        part->triangles.push_back(face);
      }
    }
    if (!part->triangles.empty()) {
      part->positions = p;
      local.chunks[i] = std::move(part);
    }
  }
  return true;
}

// Bound both chord-length error and inverse-parameter interpolation error. Even a
// straight cubic can have a non-uniform speed. Subdivide that case as well.
void tabulate(Cubic curve, double t0, double t1, std::vector<Knot>& table) {
  const auto chord = curve.d - curve.a;
  const double polygon =
      length_xy(curve.b - curve.a) + length_xy(curve.c - curve.b) + length_xy(curve.d - curve.c);
  if (polygon - length_xy(chord) <= 1e-6 &&
      length_xy((curve.b - curve.a) - chord * (1.0 / 3)) <= 0.00005 &&
      length_xy((curve.d - curve.c) - chord * (1.0 / 3)) <= 0.00005) {
    table.push_back({t1, table.back().arc_m + (polygon + length_xy(chord)) * 0.5});
    return;
  }
  const Point ab = (curve.a + curve.b) * 0.5;
  const Point bc = (curve.b + curve.c) * 0.5;
  const Point cd = (curve.c + curve.d) * 0.5;
  const Point left = (ab + bc) * 0.5;
  const Point right = (bc + cd) * 0.5;
  const Point mid = (left + right) * 0.5;
  const double half = (t0 + t1) * 0.5;
  tabulate({curve.a, ab, left, mid}, t0, half, table);
  tabulate({mid, right, cd, curve.d}, half, t1, table);
}

Status sample(const world::Snapshot& scene, std::span<const PathPoint> points, int width_mm,
              PathOptions options, std::vector<PathSample>& output) {
  std::vector<Knot> table;
  double start_m = 0;
  for (std::size_t i = 0; i + 1 < points.size(); ++i) {
    const auto curve = segment(points, i);
    table.clear();
    table.push_back({});
    tabulate(curve, 0, 1, table);
    const double length = table.back().arc_m;
    const auto count = static_cast<std::size_t>(std::ceil(length * 1000 / options.max_spacing_mm));
    if (count + output.size() + (i == 0 ? 1U : 0U) > max_samples) {
      return {Error::capacity, "Path exceeds the sample budget"};
    }
    std::size_t upper = 1;
    for (std::size_t j = i == 0 ? 0 : 1; j <= count; ++j) {
      const double s = length * (static_cast<double>(j) / static_cast<double>(count));
      while (table[upper].arc_m < s) {
        ++upper;
      }
      const auto lo = table[upper - 1];
      const auto hi = table[upper];
      const double t = std::lerp(lo.t, hi.t, (s - lo.arc_m) / (hi.arc_m - lo.arc_m));
      auto origin = curve.position(t).narrow();
      origin.z = options.origin_z_m;
      const auto hit = scene.surface_below(origin, options.max_drop_m);
      if (!hit || !detail::finite(hit->position) || !(hit->normal.z > 0)) {
        return {Error::invalid_input, "No walkable surface under the centre line"};
      }
      const auto n = detail::wide(hit->normal);
      auto tangent = curve.tangent(t);
      if (length_xy(tangent) < 1e-12) {
        return {Error::invalid_input, "Path reverses at a control point"};
      }
      tangent.z = -dot_xy(tangent, n) / n.z;
      const double norm = std::hypot(length_xy(tangent), tangent.z);
      output.push_back(
          {(start_m + s) * 1000, hit->position, (tangent * (1 / norm)).narrow(), width_mm});
    }
    start_m += length;
  }
  return {};
}

using Controls = std::array<PathPoint, max_controls>;

bool decode_route(const world::Path& path, Controls& points) noexcept {
  if (path.points.size() > max_controls || !(path.width > 0 && path.width <= 32)) {
    return false;
  }
  for (std::size_t i = 0; i < path.points.size(); ++i) {
    const auto [x, y] = path.points[i];
    if (!(std::abs(x) <= 32 && std::abs(y) <= 32)) {
      return false;
    }
    points[i] = {static_cast<int>(std::lround(x * 1000.0)),
                 static_cast<int>(std::lround(y * 1000.0))};
  }
  return true;
}

} // namespace

bool PathSpline::matches_route(const world::Path& path) const noexcept {
  Controls points{};
  return !samples_.empty() && decode_route(path, points) &&
         std::lround(path.width * 1000.0) == samples_.front().width_mm &&
         std::ranges::equal(controls_, std::span(points).first(path.points.size()));
}

nature::Status PathSpline::build(const world::Snapshot& scene, const world::Path& path,
                                 PathOptions options) noexcept {
  Controls points{};
  if (!decode_route(path, points)) {
    return invalid;
  }
  return build(scene, std::span(points).first(path.points.size()),
               static_cast<int>(std::lround(path.width * 1000.0)), options);
}

nature::Status PathSpline::build(const world::Snapshot& scene, std::span<const PathPoint> points,
                                 std::int32_t width_mm, PathOptions options) noexcept try {
  if (points.size() < 2 || points.size() > max_controls || width_mm <= 0 || width_mm > limit_mm ||
      options.max_spacing_mm <= 0 || !std::isfinite(options.origin_z_m) ||
      !std::isfinite(options.max_drop_m) || options.max_drop_m < 0 || !detail::valid_lakes(scene)) {
    return invalid;
  }
  for (std::size_t i = 0; i < points.size(); ++i) {
    const auto [x, y] = points[i];
    if (x < -limit_mm || x > limit_mm || y < -limit_mm || y > limit_mm ||
        (i > 0 && points[i - 1] == points[i])) {
      return invalid;
    }
  }
  PathSpline candidate;
  candidate.controls_.assign(points.begin(), points.end());
  world::Snapshot local;
  if (!corridor(scene, points, width_mm, local)) {
    return invalid;
  }
  if (auto result = sample(local, points, width_mm, options, candidate.samples_); !result) {
    return result;
  }
  candidate.index_segments(0, candidate.samples_.size() - 1);
  if (auto result = candidate.build_strip(local, options); !result) {
    return result;
  }
  *this = std::move(candidate);
  return {};
} catch (...) {
  return {Error::initialization, "Could not allocate path geometry"};
}

std::size_t PathSpline::index_segments(std::size_t first, std::size_t last) {
  const std::size_t index = nodes_.size();
  const auto p = samples_[first].position_m;
  Node bounds{p.x, p.x, p.y, p.y, first, last};
  nodes_.push_back(bounds);
  if (last - first <= 8) {
    for (std::size_t i = first + 1; i <= last; ++i) {
      const auto q = detail::wide(samples_[i].position_m);
      bounds.x_min = std::min(bounds.x_min, q.x);
      bounds.x_max = std::max(bounds.x_max, q.x);
      bounds.y_min = std::min(bounds.y_min, q.y);
      bounds.y_max = std::max(bounds.y_max, q.y);
    }
  } else {
    const auto mid = first + (last - first) / 2;
    const auto left = index_segments(first, mid);
    bounds.right = index_segments(mid, last);
    const auto& a = nodes_[left];
    const auto& b = nodes_[bounds.right];
    bounds.x_min = std::min(a.x_min, b.x_min);
    bounds.x_max = std::max(a.x_max, b.x_max);
    bounds.y_min = std::min(a.y_min, b.y_min);
    bounds.y_max = std::max(a.y_max, b.y_max);
  }
  nodes_[index] = bounds;
  return index;
}

double PathSpline::nearest(std::size_t index, double x, double y, double best_sq) const noexcept {
  const auto& node = nodes_[index];
  if (node.right == 0) {
    for (std::size_t i = node.first; i < node.last; ++i) {
      best_sq = std::min(
          best_sq, detail::segment_distance_sq(detail::wide(samples_[i].position_m),
                                               detail::wide(samples_[i + 1].position_m), {x, y}));
    }
    return best_sq;
  }
  const auto bound = [&](std::size_t child) {
    const auto& b = nodes_[child];
    const double dx = x - std::clamp(x, b.x_min, b.x_max);
    const double dy = y - std::clamp(y, b.y_min, b.y_max);
    return dx * dx + dy * dy;
  };
  auto first = index + 1;
  auto second = node.right;
  if (bound(second) < bound(first)) {
    std::swap(first, second);
  }
  if (bound(first) < best_sq) {
    best_sq = nearest(first, x, y, best_sq);
  }
  return bound(second) < best_sq ? nearest(second, x, y, best_sq) : best_sq;
}

double PathSpline::distance_to_path_mm(std::int32_t x_mm, std::int32_t y_mm) const noexcept {
  constexpr double infinity = std::numeric_limits<double>::infinity();
  return nodes_.empty() ? infinity
                        : std::sqrt(nearest(0, x_mm / 1000.0, y_mm / 1000.0, infinity)) * 1000;
}

bool PathSpline::excludes_vegetation(std::int32_t x_mm, std::int32_t y_mm,
                                     std::uint32_t margin_mm) const noexcept {
  if (nodes_.empty()) {
    return false;
  }
  const double radius = (samples_.front().width_mm * 0.5 + margin_mm) / 1000;
  const double limit = radius * radius;
  // One representable step above the limit distinguishes an untouched upper bound
  // from a segment lying exactly on the closed edge of the mask.
  const double bound = std::nextafter(limit, std::numeric_limits<double>::infinity());
  return nearest(0, x_mm / 1000.0, y_mm / 1000.0, bound) <= limit;
}

} // namespace wind::placement
