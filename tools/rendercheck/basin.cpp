#include "basin.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <wind/render/renderer.hpp>

namespace wind::capture {
namespace {
double square(double x) {
  return x * x;
}
double bottom(double x, double y, double shift) {
  const double u = y - shift;
  const double ripples =
      .016 * std::sin(12 * x + 3 * u) * std::cos(9 * u) + .009 * std::sin(25 * u + 6 * x);
  const double ledge = std::hypot((x + .16 * u) * .98, (u - .1 + .17 * x) * .67) +
                       .065 * std::sin(6 * u + 2 * x) + .035 * std::cos(10 * x - 3 * u);
  const double shelf = .178 - .155 * x - .072 * u - std::max(0., ledge - .69) * 1.65;
  const double summit =
      1.14 - .58 * std::abs(x - .18) - .34 * std::abs(u + .66) +
      .06 * std::sin(7 * x + u) * std::cos(9 * u) -
      2.05 * std::max(0., std::hypot(x - .23 + .11 * std::sin(5 * u), u + .68) - .36);
  const double rock = std::max(shelf, summit) + .18 * ripples;
  const double bank =
      .96 - 1.6 * (4.8 - std::max(std::abs(x), std::abs(y))) + .12 * std::sin(4 * y + 2 * x);
  const double ridge = .85 - 2.6 * std::abs(std::hypot(x - 2.8, y + 1.6) - .91);
  return std::max({-.62 + .035 * std::sin(4 * x - 1.3 * y), rock, bank, ridge});
}
world::Vec3 point(double x, double y, double shift) {
  return {static_cast<float>(x), static_cast<float>(y), static_cast<float>(bottom(x, y, shift))};
}
world::Vec3 normal(double x, double y, double shift) {
  const double a = bottom(x - spacing, y, shift) - bottom(x + spacing, y, shift);
  const double b = bottom(x, y - spacing, shift) - bottom(x, y + spacing, shift);
  const double scale = 1 / std::hypot(a, b, 2 * spacing);
  return {static_cast<float>(a * scale), static_cast<float>(b * scale),
          static_cast<float>(2 * spacing * scale)};
}
} // namespace

Basin::Basin(int shift) {
  const double offset = shift * spacing;
  scene.revision = static_cast<std::uint32_t>(shift + 1);
  scene.world_hash = "flume-" + std::to_string(scene.revision);
  std::array<std::shared_ptr<world::TerrainChunkMesh>, 4> chunks;
  for (std::uint32_t i = 0; i < chunks.size(); ++i) {
    chunks[i] = std::make_shared<world::TerrainChunkMesh>();
    chunks[i]->id = i;
    scene.chunks[i] = chunks[i];
  }
  std::vector<double> bed, depth;
  constexpr double origin = -side * spacing / 2;
  for (int j = 0; j < side; ++j) {
    for (int i = 0; i < side; ++i) {
      const double x = origin + (i + .5) * spacing, y = origin + (j + .5) * spacing;
      const auto p = point(x, y, offset);
      bed.push_back(p.z);
      // Resolve the initial gradient over several cells. A hard step in
      // the incident pulse steepens into a one-cell bore before impact.
      const double fade = std::clamp((-x - .95) / .96, 0., 1.);
      const double pulse = .78 * fade * fade * (3 - 2 * fade) *
                           std::exp(-square((x + 2.55) / .85) - square((y - .36) / 2.3));
      depth.push_back(std::hypot(x - 2.8, y + 1.6) < .91 ? 0 : std::max(0., pulse - p.z));
      if (i + 1 == side || j + 1 == side) {
        continue;
      }
      // Meet the surrounding terrain on the steep, already rocky flank.
      // Assigning the flat basin floor to the stone makes its rectangular
      // chunk boundary visible through the refracted water.
      const bool rock = p.z > -.26F && std::abs(x) < 1.45 && std::abs(y - offset) < 1.91;
      auto& mesh = *chunks[rock ? 0U : x < -1.55 ? 1U : y < 0 ? 2U : 3U];
      const auto k = static_cast<std::uint32_t>(mesh.positions.size());
      for (const auto& [dx, dy] :
           std::array<std::pair<int, int>, 4>{{{0, 0}, {1, 0}, {1, 1}, {0, 1}}}) {
        mesh.positions.push_back(point(x + dx * spacing, y + dy * spacing, offset));
        mesh.normals.push_back(normal(x + dx * spacing, y + dy * spacing, offset));
        mesh.shore.push_back({});
      }
      const auto mat = rock ? render::rock_id : render::terrain_id;
      mesh.triangles.push_back({{k, k + 1, k + 2}, mat});
      mesh.triangles.push_back({{k, k + 2, k + 3}, mat});
    }
  }
  nature::WaterGrid grid{side, side, {origin, origin}, spacing};
  grid.damp_wave_fronts = true;
  grid.drag_per_s = .53;
  grid.manning_s_m13 = .012;
  if (!water.reset(grid, bed, depth, 0, scene.revision, half_life_ticks * nature::step_s)) {
    throw std::runtime_error("Invalid basin");
  }
}

void Basin::advance() {
  if (!water.step()) {
    throw std::runtime_error("Basin step failed");
  }
}
} // namespace wind::capture
