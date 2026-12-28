#include "lod.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <tuple>
#include <utility>

namespace wind::importer {
namespace {
using assets::Corner;
using world::Vec3;
using Index = std::size_t;
using Face = std::array<Index, 3>;
using Ring = std::vector<std::pair<Index, Index>>;

Vec3 sub(Vec3 a, Vec3 b) {
  return {a.x - b.x, a.y - b.y, a.z - b.z};
}
float dot(Vec3 a, Vec3 b) {
  return a.x * b.x + a.y * b.y + a.z * b.z;
}
Vec3 normal(const Corner& a, const Corner& b, const Corner& c) {
  const auto u = sub(b.position, a.position), v = sub(c.position, a.position);
  return {u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
}
float area(const Corner& a, const Corner& b, const Corner& c) {
  return (b.uv[0] - a.uv[0]) * (c.uv[1] - a.uv[1]) - (c.uv[0] - a.uv[0]) * (b.uv[1] - a.uv[1]);
}

// A directed collapse retains the complete destination frame. Require the
// manifold link condition and reject folded geometry or inverted UV charts.
bool valid(const Mesh& vertices, const std::vector<Ring>& rings, Index from, Index to) {
  const auto& src = vertices[from];
  const auto& dst = vertices[to];
  if (dot(src.normal, dst.normal) < .75F) {
    return false;
  }
  unsigned shared = 0;
  for (const auto& [i, j] : rings[from]) {
    shared +=
        std::ranges::any_of(rings[to], [i](const auto& pair) { return pair.first == i; }) ? 1U : 0U;
    if (i == to || j == to) {
      continue;
    }
    const auto& b = vertices[i];
    const auto& c = vertices[j];
    auto n = normal(src, b, c), m = normal(dst, b, c);
    const float d = dot(n, m);
    if (d <= 0 || d * d < .5F * dot(n, n) * dot(m, m) || dot(m, dst.normal) <= 0 ||
        dot(m, b.normal) <= 0 || dot(m, c.normal) <= 0) {
      return false;
    }
    const float ratio = area(dst, b, c) / area(src, b, c);
    if (!(ratio > .2F && ratio < 5.F)) {
      return false;
    }
  }
  return shared == 2;
}

struct Graph {
  Mesh vertices;
  std::vector<Face> faces;
  std::vector<bool> fixed;
  explicit Graph(const Mesh& input) {
    // Weld by position for topology only. Keep the original corners at seams.
    std::map<std::array<float, 3>, Index> ids;
    faces.resize(input.size() / 3);
    for (Index i = 0; i < input.size(); ++i) {
      const auto& v = input[i];
      const auto p = v.position;
      const auto [it, inserted] = ids.emplace(std::array{p.x, p.y, p.z}, vertices.size());
      const auto id = it->second;
      if (inserted) {
        vertices.push_back(v);
        fixed.push_back(false);
      } else {
        const auto& a = vertices[id];
        const auto diff = sub(a.normal, v.normal);
        // Ignore sub-milliradian quantization noise when classifying normal seams.
        if (a.uv != v.uv || dot(diff, diff) > 1e-6F) {
          fixed[id] = true;
        }
      }
      faces[i / 3][i % 3] = id;
    }
    for (auto axis : {&Vec3::x, &Vec3::y, &Vec3::z}) {
      const auto [lo, hi] = std::ranges::minmax_element(
          vertices, {}, [axis](const Corner& v) { return v.position.*axis; });
      fixed[static_cast<Index>(lo - vertices.begin())] = true;
      fixed[static_cast<Index>(hi - vertices.begin())] = true;
    }
  }

  // Rank endpoints by local squared point-to-plane error. Recompute after
  // each batch of disjoint one-rings. Vertex IDs break ties deterministically.
  bool reduce(Mesh& corners, Index target) {
    std::vector<Ring> rings(vertices.size());
    for (auto f : faces) {
      for (Index j = 0; j < 3; ++j) {
        rings[f[j]].emplace_back(f[(j + 1) % 3], f[(j + 2) % 3]);
      }
    }
    std::vector<std::tuple<float, Index, Index>> edges;
    edges.reserve(faces.size() * 3);
    for (Index a = 0; a < rings.size(); ++a) {
      if (fixed[a]) {
        continue;
      }
      const auto& src = vertices[a];
      for (const auto& edge : rings[a]) {
        const auto b = edge.first;
        if (fixed[b]) {
          continue;
        }
        const auto delta = sub(vertices[b].position, src.position);
        float error = .01F * dot(delta, delta);
        for (const auto& [i, j] : rings[a]) {
          const auto n = normal(src, vertices[i], vertices[j]);
          const auto d = dot(n, delta);
          error += d * d / dot(n, n);
        }
        edges.emplace_back(error, a, b);
      }
    }
    std::ranges::sort(edges);
    std::vector<bool> busy(vertices.size());
    std::vector<Index> remap(vertices.size());
    std::iota(remap.begin(), remap.end(), Index{0});
    Index remaining = faces.size();
    for (const auto& edge : edges) {
      const auto from = std::get<1>(edge), to = std::get<2>(edge);
      if (busy[from] || busy[to] || !valid(vertices, rings, from, to)) {
        continue;
      }
      remap[from] = to;
      for (const auto& pair : rings[from]) {
        busy[pair.first] = true;
      }
      busy[from] = true;
      remaining -= 2;
      if (remaining <= target) {
        break;
      }
    }
    if (remaining == faces.size()) {
      return false;
    }
    Index out = 0;
    for (Index i = 0; i < faces.size(); ++i) {
      const auto old = faces[i];
      const Face f{remap[old[0]], remap[old[1]], remap[old[2]]};
      if (f[0] == f[1] || f[1] == f[2] || f[2] == f[0]) {
        continue;
      }
      for (Index j = 0; j < 3; ++j) {
        corners[3 * out + j] = (old[j] == f[j]) ? corners[3 * i + j] : vertices[f[j]];
      }
      faces[out++] = f;
    }
    faces.resize(out);
    corners.resize(out * 3);
    return true;
  }
};
} // namespace

Mesh simplify(const Mesh& mesh, std::size_t target_faces) {
  Graph graph(mesh);
  Mesh result = mesh;
  while (graph.faces.size() > target_faces && graph.reduce(result, target_faces)) {
  }
  return result;
}
} // namespace wind::importer
