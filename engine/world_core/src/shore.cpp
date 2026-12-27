#include "model.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <span>
#include <utility>
#include <vector>

namespace wind::world::detail {
namespace {

// Clip a CCW solid triangle to its flooded portion. Always interpolate from the wet
// endpoint so oppositely wound edges in neighboring chunks generate identical floats.
void flood(TerrainChunkMesh& mesh, const Triangle& face, std::span<const float> margin,
           float level) {
  std::array<WaterVertex, 4> polygon{};
  std::size_t count = 0;
  auto previous = face.indices.back();
  for (const auto current : face.indices) {
    const bool wet = margin[current] > 0;
    if (wet != (margin[previous] > 0)) {
      const auto a = wet ? current : previous;
      const auto b = wet ? previous : current;
      const float t = margin[a] / (margin[a] - margin[b]);
      const auto p = mesh.positions[a];
      const auto q = mesh.positions[b];
      polygon[count++] = {{std::lerp(p.x, q.x, t), std::lerp(p.y, q.y, t), level},
                          std::max(0.0F, level - std::lerp(p.z, q.z, t))};
    }
    if (wet) {
      const auto p = mesh.positions[current];
      polygon[count++] = {{p.x, p.y, level}, level - p.z};
    }
    previous = current;
  }
  for (std::size_t i = 2; i < count; ++i) {
    const auto a = polygon[0].position;
    const auto b = polygon[i - 1].position;
    const auto c = polygon[i].position;
    if ((b.x - a.x) * (c.y - a.y) > (b.y - a.y) * (c.x - a.x)) {
      mesh.water.push_back({polygon[0], polygon[i - 1], polygon[i]});
    }
  }
}

// Join positive wet-band coordinates along real triangle edges. Component
// zero is the water surface. A low pocket behind a dry ridge has no seed.
struct ShoreGraph {
  explicit ShoreGraph(std::size_t count) : parent(count) {
    std::iota(parent.begin(), parent.end(), std::size_t{0});
  }

  std::size_t root(std::size_t i) {
    while (parent[i] != i) {
      parent[i] = parent[parent[i]];
      i = parent[i];
    }
    return i;
  }

  void join(std::size_t a, std::size_t b) {
    const auto x = root(a);
    const auto y = root(b);
    parent[std::max(x, y)] = std::min(x, y);
  }

  std::vector<std::size_t> parent;
  std::map<std::array<float, 3>, std::size_t> seams;
};

constexpr float unset = std::numeric_limits<float>::lowest();

struct Region {
  std::size_t start{};
  std::vector<ShoreSample> shore;
  std::vector<bool> covered;
};

} // namespace

void add_water(Snapshot& draft, Rebuilt& rebuilt) {
  std::map<int, std::vector<const Lake*>, std::greater<>> levels;
  for (const auto& lake : draft.lakes) {
    levels[lake.water_level_mm].push_back(&lake);
  }
  std::array<Region, Dirty{}.size()> regions;
  std::size_t count = 1;
  for (const auto& mesh : draft.chunks) {
    auto& region = regions[mesh->id];
    region.start = count;
    region.shore.resize(mesh->positions.size(), ShoreSample{unset});
    region.covered.resize(mesh->triangles.size());
    count += mesh->positions.size();
  }

  // Keep levels independent. Merge coplanar pools before testing reachability
  // on the final bed, including strokes after the lake command.
  for (const auto& [level_mm, group] : levels) {
    const float level = meters(level_mm);
    ShoreGraph graph(count);
    std::vector<float> band(count, unset);
    for (const auto& mesh : draft.chunks) {
      auto& region = regions[mesh->id];
      const auto base = region.start;
      std::vector<float> margin(mesh->positions.size(), unset);
      for (std::size_t i = 0; i < margin.size(); ++i) {
        const auto p = mesh->positions[i];
        for (const Lake* lake : group) {
          const float x = p.x - lake->center.x;
          const float y = p.y - lake->center.y;
          const float inside = lake->radius - std::sqrt(x * x + y * y);
          const float distance = std::min(inside, level - p.z);
          margin[i] = std::max(margin[i], distance);
          if (inside >= 0) {
            band[base + i] = std::max(band[base + i], 1 + distance / meters(lake->wet_band_mm));
          }
        }
        // Weld matching boundary vertices without crossing a vertical gap.
        if (band[base + i] > 0 && (p.x == 0 || p.y == 0)) {
          const auto key = std::array{p.x, p.y, p.z};
          graph.join(base + i, graph.seams.try_emplace(key, base + i).first->second);
        }
      }
      for (std::size_t i = 0; i < mesh->triangles.size(); ++i) {
        const auto& face = mesh->triangles[i];
        const auto [a, b, c] = face.indices;
        auto previous = face.indices.back();
        for (const auto vertex : face.indices) {
          if (band[base + vertex] > 0 && band[base + previous] > 0) {
            graph.join(base + vertex, base + previous);
          }
          previous = vertex;
        }
        if (region.covered[i] || std::max({margin[a], margin[b], margin[c]}) <= 0) {
          continue;
        }
        graph.join(0, base + (margin[a] > 0 ? a : (margin[b] > 0 ? b : c)));
        if (rebuilt[mesh->id]) {
          flood(*rebuilt[mesh->id], face, margin, level);
        }
        region.covered[i] = std::min({margin[a], margin[b], margin[c]}) >= 0;
      }
    }
    for (auto& region : regions) {
      for (std::size_t i = 0; i < region.shore.size(); ++i) {
        const auto index = region.start + i;
        // Keep negative values for the signed interpolation across steep banks.
        if (band[index] <= 0 || graph.root(index) == 0) {
          auto& coordinate = region.shore[i].coordinate;
          coordinate = std::max(coordinate, band[index]);
        }
      }
    }
  }

  for (std::size_t i = 0; i < regions.size(); ++i) {
    auto& shore = regions[i].shore;
    std::ranges::replace(shore, ShoreSample{unset}, ShoreSample{});
    if (shore == draft.chunks[i]->shore) {
      continue;
    }
    // A stroke in a different chunk can sever or restore a wet path. Copy
    // only if its channel changed, never mutate an earlier snapshot.
    if (!rebuilt[i]) {
      rebuilt[i] = std::make_shared<TerrainChunkMesh>(*draft.chunks[i]);
      draft.chunks[i] = rebuilt[i];
    }
    rebuilt[i]->shore = std::move(shore);
  }
}

} // namespace wind::world::detail
