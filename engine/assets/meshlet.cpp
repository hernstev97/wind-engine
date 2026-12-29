#include "meshlet.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <new>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace wind::assets {
namespace {
using Index = std::uint32_t;
using world::Vec3;
using D3 = std::array<double, 3>;

D3 delta(Vec3 a, Vec3 b) {
  return {double(a.x) - b.x, double(a.y) - b.y, double(a.z) - b.z};
}
double dot(D3 a, D3 b) {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
D3 scale(D3 v, double s) {
  return {v[0] * s, v[1] * s, v[2] * s};
}
Vec3 narrow(D3 v) {
  return {static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2])};
}

struct Bounds {
  Vec3 low, high;
  void add(Vec3 p) {
    for (auto axis : {&Vec3::x, &Vec3::y, &Vec3::z}) {
      low.*axis = std::min(low.*axis, p.*axis);
      high.*axis = std::max(high.*axis, p.*axis);
    }
  }
  [[nodiscard]] Vec3 center() const {
    return {static_cast<float>((double(low.x) + high.x) * .5),
            static_cast<float>((double(low.y) + high.y) * .5),
            static_cast<float>((double(low.z) + high.z) * .5)};
  }
};

struct Face {
  Index first, joint;
  D3 center, normal;
  double area;
  [[nodiscard]] double coordinate(unsigned axis) const {
    return axis < 3 ? center[axis] : normal[axis - 3];
  }
};

// Split along the largest extent in position or normal space. Scale the
// latter by local triangle size so folds separate near the leaves. Ties
// always use the source offset. Leaf order is independent of nth_element.
void partition(std::span<Face> faces) {
  std::array<double, 6> lo{}, hi{};
  for (unsigned k = 0; k < 6; ++k) {
    lo[k] = hi[k] = faces.front().coordinate(k);
  }
  double area = 0;
  for (const auto& f : faces) {
    area += f.area;
    for (unsigned k = 0; k < 6; ++k) {
      lo[k] = std::min(lo[k], f.coordinate(k));
      hi[k] = std::max(hi[k], f.coordinate(k));
    }
  }
  const double weight = 3 * std::sqrt(area / static_cast<double>(faces.size()));
  double largest = 0;
  unsigned axis = 0;
  for (unsigned k = 0; k < 6; ++k) {
    const double extent = (hi[k] - lo[k]) * (k < 3 ? 1 : weight);
    if (extent > largest) {
      largest = extent;
      axis = k;
    }
  }
  std::ranges::nth_element(faces, faces.begin() + static_cast<std::ptrdiff_t>(faces.size() / 2),
                           [axis](const Face& a, const Face& b) {
                             const auto x = a.coordinate(axis), y = b.coordinate(axis);
                             return x == y ? a.first < b.first : x < y;
                           });
}

struct Builder {
  std::span<const RigidVertex> vertices;
  std::span<const Index> indices;
  RigidClusters out;
  std::vector<Index> marks;
  Index marker{1};

  bool fits(std::span<const Face> faces) {
    if (faces.size() > cluster_triangles) {
      return false;
    }
    unsigned count = 0;
    for (const auto& f : faces) {
      for (Index id : indices.subspan(f.first, 3)) {
        if (marks[id] != marker) {
          marks[id] = marker;
          ++count;
        }
      }
    }
    ++marker;
    return count <= cluster_vertices;
  }

  bool emit(std::span<Face> faces) {
    if (!fits(faces)) {
      partition(faces);
      const auto mid = faces.size() / 2;
      return emit(faces.first(mid)) && emit(faces.subspan(mid));
    }
    std::ranges::sort(faces, {}, &Face::first);
    Cluster c;
    c.first_index = static_cast<Index>(out.indices.size());
    c.index_count = static_cast<Index>(3 * faces.size());
    const auto p = vertices[indices[faces.front().first]].position;
    Bounds bounds{p, p};
    D3 sum{};
    for (const auto& f : faces) {
      for (Index id : indices.subspan(f.first, 3)) {
        bounds.add(vertices[id].position);
        out.indices.push_back(id);
      }
      for (unsigned k = 0; k < 3; ++k) {
        sum[k] += f.normal[k];
      }
    }
    c.center = bounds.center();
    double r2 = 0;
    for (Index id : std::span(out.indices).subspan(c.first_index)) {
      const auto d = delta(vertices[id].position, c.center);
      r2 = std::max(r2, dot(d, d));
    }
    // Fit around the stored float center, then pad for float dot products.
    const auto radius = std::sqrt(r2) * (1 + 1e-6);
    if (radius >= std::numeric_limits<float>::max()) {
      return false;
    }
    c.radius = std::nextafter(static_cast<float>(radius), std::numeric_limits<float>::max());
    if (dot(sum, sum) > 1e-18) {
      c.axis = narrow(scale(sum, 1 / std::sqrt(dot(sum, sum))));
      const auto axis = delta(c.axis, {});
      const auto unit = scale(axis, 1 / std::sqrt(dot(axis, axis)));
      double cosine = 1;
      for (const auto& f : faces) {
        cosine = std::min(cosine, dot(unit, f.normal));
      }
      if (cosine > 0) {
        c.cutoff = std::min(1.0F, static_cast<float>(std::sqrt(1 - cosine * cosine)) + 1e-5F);
      }
    }
    out.clusters.push_back(c);
    return true;
  }
};

bool valid_size(std::size_t n) {
  return n > 0 && n % 3 == 0 && n <= std::numeric_limits<Index>::max();
}

world::Status invalid() {
  return {2, "INVALID_MESH", "Invalid meshlet input", {}, {}};
}
} // namespace

world::Status build_rigid_clusters(std::span<const RigidVertex> vertices,
                                   std::span<const Index> indices, RigidClusters& result) noexcept
    try {
  if (!valid_size(indices.size()) || vertices.empty() ||
      vertices.size() > std::numeric_limits<Index>::max()) {
    return invalid();
  }
  std::vector<Face> faces;
  faces.reserve(indices.size() / 3);
  for (std::size_t i = 0; i < indices.size(); i += 3) {
    for (Index id : indices.subspan(i, 3)) {
      if (id >= vertices.size() || vertices[id].joint != vertices[indices[i]].joint) {
        return invalid();
      }
    }
    const auto a = vertices[indices[i]].position, b = vertices[indices[i + 1]].position,
               c = vertices[indices[i + 2]].position;
    const auto u = delta(b, a), v = delta(c, a);
    const D3 n{u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
    const auto area = std::sqrt(dot(n, n));
    if (!std::isfinite(area) || area == 0) {
      return invalid();
    }
    faces.push_back({static_cast<Index>(i),
                     vertices[indices[i]].joint,
                     {(double(a.x) + b.x + c.x) / 3, (double(a.y) + b.y + c.y) / 3,
                      (double(a.z) + b.z + c.z) / 3},
                     scale(n, 1 / area),
                     area});
  }
  if (!std::ranges::is_sorted(faces, {}, &Face::joint)) {
    std::ranges::sort(faces, {}, &Face::joint);
  }
  Builder builder{vertices, indices, {}, std::vector<Index>(vertices.size())};
  builder.out.indices.reserve(indices.size());
  auto remaining = std::span(faces);
  while (!remaining.empty()) {
    const auto joint = remaining.front().joint;
    const auto end =
        std::ranges::find_if(remaining, [joint](const Face& f) { return f.joint != joint; });
    const auto count = static_cast<std::size_t>(end - remaining.begin());
    if (!builder.emit(remaining.first(count))) {
      return invalid();
    }
    remaining = remaining.subspan(count);
  }
  result = std::move(builder.out);
  return {};
} catch (const std::bad_alloc&) {
  return {4, "OUT_OF_MEMORY", {}, {}, {}};
} catch (...) {
  return invalid();
}

world::Status build_clusters(std::span<const Corner> corners, ClusterMesh& result) noexcept try {
  if (!valid_size(corners.size())) {
    return invalid();
  }
  std::vector<Corner> vertices;
  std::vector<RigidVertex> points;
  std::vector<Index> indices;
  indices.reserve(corners.size());
  std::unordered_map<std::string_view, Index> ids;
  ids.reserve(corners.size() / 4);
  for (const auto& c : corners) {
    for (float value : std::bit_cast<std::array<float, 12>>(c)) {
      if (!std::isfinite(value)) {
        return invalid();
      }
    }
    const std::string_view bytes(reinterpret_cast<const char*>(&c), sizeof(c));
    const auto [it, inserted] = ids.try_emplace(bytes, static_cast<Index>(vertices.size()));
    if (inserted) {
      vertices.push_back(c);
      points.push_back({c.position, 0});
    }
    indices.push_back(it->second);
  }
  RigidClusters mesh;
  if (auto status = build_rigid_clusters(points, indices, mesh); !status) {
    return status;
  }
  result = {std::move(vertices), std::move(mesh.indices), std::move(mesh.clusters)};
  return {};
} catch (const std::bad_alloc&) {
  return {4, "OUT_OF_MEMORY", {}, {}, {}};
} catch (...) {
  return invalid();
}
} // namespace wind::assets
