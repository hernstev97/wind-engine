#include "geometry.hpp"
#include "surface.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <utility>
#include <wind/placement/layout.hpp>
#include <wind/placement/meadow_packer.hpp>
#include <wind/placement/path_spline.hpp>

namespace wind::placement {
namespace {

using nature::Error;
using nature::Status;
using world::Vec3;
constexpr std::uint32_t side_m = 64;
constexpr std::uint32_t outside = std::numeric_limits<std::uint32_t>::max();
constexpr Status bad_field{Error::invalid_input, "Invalid meadow grid or channels"};

// Preserve both chunk order and face order. Even a ray exactly on a shared edge
// must use the world's distance rounding and tie break for its geometric normal.
std::size_t bin(float value_m) noexcept {
  return static_cast<std::size_t>(std::clamp(value_m + side_m * 0.5, 0.0, side_m - 1.0));
}

struct TriangleGrid {
  std::vector<world::Snapshot> cells{static_cast<std::size_t>(side_m) * side_m};

  bool index(const world::Snapshot& scene) {
    bool any = false;
    for (std::size_t slot = 0; slot < scene.chunks.size(); ++slot) {
      const auto& chunk = scene.chunks[slot];
      if (!chunk) {
        continue;
      }
      const auto& p = chunk->positions;
      std::vector<std::shared_ptr<world::TerrainChunkMesh>> patches(cells.size());
      for (const auto& triangle : chunk->triangles) {
        const auto [i, j, k] = triangle.indices;
        if (std::max({i, j, k}) >= p.size() || !detail::finite(p[i]) || !detail::finite(p[j]) ||
            !detail::finite(p[k])) {
          return false;
        }
        any = true;
        const auto [x0, x1] = std::minmax({p[i].x, p[j].x, p[k].x});
        const auto [y0, y1] = std::minmax({p[i].y, p[j].y, p[k].y});
        for (auto y = bin(y0); y <= bin(y1); ++y) {
          for (auto x = bin(x0); x <= bin(x1); ++x) {
            auto& mesh = patches[y * side_m + x];
            if (!mesh) {
              mesh = std::make_shared<world::TerrainChunkMesh>();
              mesh->id = chunk->id;
            }
            // Only indexed positions and faces participate in a geometric raycast.
            const auto first = static_cast<std::uint32_t>(mesh->positions.size());
            mesh->positions.insert(mesh->positions.end(), {p[i], p[j], p[k]});
            mesh->triangles.push_back({{first, first + 1, first + 2}, triangle.material_id});
          }
        }
      }
      for (std::size_t i = 0; i < cells.size(); ++i) {
        cells[i].chunks[slot] = std::move(patches[i]);
      }
    }
    return any;
  }

  [[nodiscard]] std::optional<world::Hit> project(float x, float y) const noexcept {
    return cells[bin(y) * side_m + bin(x)].surface_below({x, y, 64}, 128);
  }
};

bool wet(const world::Snapshot& scene, Vec3 point, float clearance_m) noexcept {
  for (const auto& lake : scene.lakes) {
    const double x = static_cast<double>(point.x) - lake.center.x;
    const double y = static_cast<double>(point.y) - lake.center.y;
    if (static_cast<double>(point.z) - lake.center.z <= clearance_m &&
        x * x + y * y <= static_cast<double>(lake.radius) * lake.radius) {
      return true;
    }
  }
  return false;
}

// Fixed integer permutation. Accepted candidates never consume randomness for other cells.
std::uint32_t mix(std::uint32_t x) noexcept {
  x ^= x >> 16U;
  x *= 0x7feb352dU;
  x ^= x >> 15U;
  x *= 0x846ca68bU;
  return x ^ (x >> 16U);
}

int jitter_mm(std::uint32_t stratum, std::uint32_t count, std::uint32_t random) noexcept {
  constexpr auto extent = side_m * 1000;
  const auto lo = stratum * extent / count;
  const auto hi = (stratum + 1) * extent / count;
  return static_cast<int>(lo + random % (hi - lo)) - static_cast<int>(extent / 2);
}

struct Axis {
  std::uint32_t first;
  float weight;
};

Axis axis(double position, double origin, double spacing, std::size_t count) noexcept {
  const double last = static_cast<double>(count - 1);
  const double cell = std::clamp((position - origin) / spacing - 0.5, 0.0, last);
  const auto first = static_cast<std::uint32_t>(std::min(cell, std::max(0.0, last - 1)));
  return {first, static_cast<float>(cell - first)};
}

} // namespace

Status MeadowInstancePacker::build(const world::Snapshot& scene, std::span<const PathSpline> paths,
                                   GrassScatter scatter) noexcept try {
  const auto side = scatter.strata_per_axis;
  if (side == 0 || side > 1024 || !(scatter.min_normal_z >= 0 && scatter.min_normal_z <= 1) ||
      !(scatter.height_m >= 0.01F && scatter.height_m <= 5) ||
      !std::isfinite(scatter.shore_clearance_m) || scatter.shore_clearance_m < 0 ||
      !detail::valid_lakes(scene) || (!paths.empty() && paths.size() < scene.paths.size()) ||
      std::ranges::any_of(paths, [](const auto& path) { return path.samples().empty(); })) {
    return {Error::invalid_input, "Invalid scatter rules, water or path masks"};
  }
  TriangleGrid terrain;
  if (!terrain.index(scene)) {
    return {Error::invalid_input, "Missing or invalid terrain faces"};
  }
  std::vector<PathSpline> generated;
  if (paths.empty()) {
    generated.resize(scene.paths.size());
    for (std::size_t i = 0; i < scene.paths.size(); ++i) {
      if (auto status = generated[i].build(scene, scene.paths[i]); !status) {
        return status;
      }
    }
    paths = generated;
  } else {
    for (std::size_t i = 0; i < scene.paths.size(); ++i) {
      if (!paths[i].matches_route(scene.paths[i])) {
        return {Error::invalid_input, "Stale grass path mask"};
      }
    }
  }

  MeadowInstancePacker next;
  // A manually placed bridge need not have a path. Include both approaches
  // and a small border for overhanging leaves along the deck.
  struct Deck {
    detail::Point start, axis;
    double length;
  };
  std::vector<Deck> decks;
  for (const auto& item : scene.placements) {
    if (item.prefab == "timber-bridge") {
      const auto a = detail::wide(item.position), ab = detail::wide(item.end) - a;
      const auto length = detail::length_xy(ab);
      if (!(length > 0)) {
        return {Error::invalid_input, "Missing bridge span"};
      }
      decks.push_back({a, ab * (1 / length), length});
    }
  }
  next.height_m_ = scatter.height_m;
  next.capacity_ = static_cast<std::size_t>(side) * side;
  next.ring_fade_ = {};
  next.instances_.reserve(next.capacity_);
  for (std::uint32_t row = 0; row < side; ++row) {
    for (std::uint32_t column = 0; column < side; ++column) {
      const auto id = 1 + row * side + column;
      const auto seed = mix(id ^ scatter.seed);
      const int x = jitter_mm(column, side, mix(seed + 1));
      const int y = jitter_mm(row, side, mix(seed + 2));
      if (std::ranges::any_of(paths, [&](const PathSpline& path) {
            return path.excludes_vegetation(x, y, scatter.path_margin_mm);
          })) {
        continue;
      }
      const auto hit = terrain.project(static_cast<float>(x) / 1000, static_cast<float>(y) / 1000);
      if (!hit || hit->normal.z <= 0 || hit->normal.z < scatter.min_normal_z ||
          wet(scene, hit->position, scatter.shore_clearance_m) ||
          std::ranges::any_of(
              decks,
              [&](const Deck& deck) {
                const auto v = detail::wide(hit->position) - deck.start;
                const auto along = detail::dot_xy(v, deck.axis);
                const auto across = v.y * deck.axis.x - v.x * deck.axis.y;
                const double margin = scatter.path_margin_mm * .001;
                return along >= -margin && along <= deck.length + margin &&
                       std::abs(across) <= deck_half_width_m + margin;
              })) {
        continue;
      }
      const float yaw = static_cast<float>(seed >> 8U) * (2 * std::numbers::pi_v<float> / 16777216);
      next.instances_.push_back({.anchor_m = hit->position,
                                 .yaw_rad = yaw,
                                 .normal = hit->normal,
                                 .height_m = scatter.height_m,
                                 .variation_seed = seed,
                                 .instance_id = id});
    }
  }

  const auto size = next.instances_.size();
  next.x_.reserve(size);
  next.y_.reserve(size);
  next.z_.reserve(size);
  next.ids_.reserve(size);
  next.seeds_.reserve(size);
  for (const auto& blade : next.instances_) {
    next.x_.push_back(blade.anchor_m.x);
    next.y_.push_back(blade.anchor_m.y);
    next.z_.push_back(blade.anchor_m.z);
    next.ids_.push_back(blade.instance_id);
    next.seeds_.push_back(blade.variation_seed);
  }
  next.cells_.resize(size);
  next.weight_x_.resize(size);
  next.weight_y_.resize(size);
  *this = std::move(next);
  return {};
} catch (...) {
  return {Error::initialization, "Could not allocate grass buffers"};
}

void MeadowInstancePacker::reserve_fixed(std::size_t max_instances, float blade_length_m,
                                         GrassRingFade fade) {
  MeadowInstancePacker next;
  next.capacity_ = max_instances;
  next.height_m_ = blade_length_m;
  next.ring_fade_ = fade;
  next.instances_.reserve(max_instances);
  next.x_.reserve(max_instances);
  next.y_.reserve(max_instances);
  next.z_.reserve(max_instances);
  next.ids_.reserve(max_instances);
  next.seeds_.reserve(max_instances);
  next.cells_.reserve(max_instances);
  next.weight_x_.reserve(max_instances);
  next.weight_y_.reserve(max_instances);
  *this = std::move(next);
}

void MeadowInstancePacker::begin_ring_pack() noexcept {
  instances_.clear();
  x_.clear();
  y_.clear();
  z_.clear();
  ids_.clear();
  seeds_.clear();
  cells_.clear();
  weight_x_.clear();
  weight_y_.clear();
  mapped_ = {0, 0};
}

void MeadowInstancePacker::push_ring_instance(const PackedGrassInstance& blade) noexcept {
  if (instances_.size() >= capacity_) {
    return;
  }
  instances_.push_back(blade);
  x_.push_back(blade.anchor_m.x);
  y_.push_back(blade.anchor_m.y);
  z_.push_back(blade.anchor_m.z);
  ids_.push_back(blade.instance_id);
  seeds_.push_back(blade.variation_seed);
  cells_.push_back(outside);
  weight_x_.push_back(0.0F);
  weight_y_.push_back(0.0F);
}

void MeadowInstancePacker::map_cells(const nature::MeadowConfig& grid) noexcept {
  const double end_x = grid.origin_m.x + grid.cell_m * static_cast<double>(grid.columns);
  const double end_y = grid.origin_m.y + grid.cell_m * static_cast<double>(grid.rows);
  const auto stride = static_cast<std::uint32_t>(grid.columns);
  for (std::size_t i = 0; i < cells_.size(); ++i) {
    if (x_[i] < grid.origin_m.x || x_[i] >= end_x || y_[i] < grid.origin_m.y || y_[i] >= end_y) {
      cells_[i] = outside;
      continue;
    }
    const auto x = axis(x_[i], grid.origin_m.x, grid.cell_m, grid.columns);
    const auto y = axis(y_[i], grid.origin_m.y, grid.cell_m, grid.rows);
    cells_[i] = x.first + y.first * stride;
    weight_x_[i] = x.weight;
    weight_y_[i] = y.weight;
  }
  mapped_ = grid;
}

Status MeadowInstancePacker::update_from_meadow(const nature::MeadowView& view) noexcept {
  if (height_m_ == 0 || !view.valid_channels()) {
    return bad_field;
  }
  if (!mapped_.same_mapping(view.grid)) {
    map_cells(view.grid);
  }
  const auto height = static_cast<float>(view.grid.height_m);
  const auto depth = view.depth_m;
  const std::array channels{view.bend_x_m, view.bend_y_m, view.lay_x, view.lay_y};
  const auto right = view.grid.columns > 1 ? 1U : 0U;
  const auto down = view.grid.rows > 1 ? static_cast<std::uint32_t>(view.grid.columns) : 0U;
  for (std::size_t i = 0; i < instances_.size(); ++i) {
    auto& blade = instances_[i];
    const auto a = cells_[i];
    if (a == outside) {
      blade.height_m = height_m_;
      blade.bend_x_m = blade.bend_y_m = blade.trample_depth_m = blade.lay_x = blade.lay_y = 0;
      continue;
    }
    const float x = weight_x_[i], y = weight_y_[i];
    const float w00 = (1 - x) * (1 - y), w01 = x * (1 - y), w10 = (1 - x) * y, w11 = x * y;
    const auto sample = [&](std::span<const float> channel) {
      const float value = (channel[a] * w00 + channel[a + right] * w01) +
                          (channel[a + down] * w10 + channel[a + down + right] * w11);
      return std::abs(value) < 1.0e-10F ? 0.0F : value; // spring resolution, also clears subnormals
    };
    blade.height_m = height;
    // Sample the two horizontal vectors together in upload order.
    std::array<float, 4> row{};
    for (std::size_t k = 0; k < channels.size(); ++k) {
      row[k] = sample(channels[k]);
    }
    blade.bend_x_m = row[0];
    blade.bend_y_m = row[1];
    blade.lay_x = row[2];
    blade.lay_y = row[3];
    blade.trample_depth_m = std::min(blade.height_m, sample(depth));
  }
  return {};
}

GrassCullResult GrassFrustumCuller::cull(const MeadowInstancePacker& meadow,
                                         const GrassFrustum& frustum,
                                         std::span<std::uint32_t> visible_ids) noexcept {
  constexpr GrassCullResult invalid{0, {Error::invalid_input, "Invalid grass frustum or buffer"}};
  const float range_sq = frustum.max_distance_m * frustum.max_distance_m;
  if (meadow.height_m_ == 0 || !detail::finite(frustum.camera_m) || frustum.max_distance_m < 0 ||
      !std::isfinite(range_sq) || frustum.lod >= 32) {
    return invalid;
  }
  for (const auto& [n, d] : frustum.planes) {
    // Support both bounded 64 m worlds and 15 km^2 streaming ring coordinates.
    const float bound = 8192.0F * (std::abs(n.x) + std::abs(n.y) + std::abs(n.z)) + std::abs(d);
    if (n == Vec3{} || !std::isfinite(bound)) {
      return invalid;
    }
  }

  const auto mask = (1U << frustum.lod) - 1;
  const auto count = meadow.ids_.size();
  const auto compact = [&](bool write) {
    // Separate vectorizable plane tests from ordered compaction. All passes use
    // identical float32 expressions, including the preflight for a short buffer.
    std::array<std::uint32_t, 64> keep{};
    std::uint32_t visible = 0;
    for (std::size_t base = 0; base < count; base += keep.size()) {
      const auto batch = std::min(count - base, keep.size());
      for (std::size_t j = 0; j < batch; ++j) {
        const auto i = base + j;
        const float x = meadow.x_[i], y = meadow.y_[i], z = meadow.z_[i];
        const float dx = x - frustum.camera_m.x, dy = y - frustum.camera_m.y,
                    dz = z - frustum.camera_m.z;
        auto inside = static_cast<std::uint32_t>((meadow.seeds_[i] & mask) == 0);
        inside &= static_cast<std::uint32_t>(dx * dx + dy * dy + dz * dz <= range_sq);
        for (const auto& [n, d] : frustum.planes) {
          inside &= static_cast<std::uint32_t>(n.x * x + n.y * y + n.z * z + d >= 0);
        }
        keep[j] = inside;
      }
      for (std::size_t j = 0; j < batch; ++j) {
        if (write && keep[j] != 0) {
          visible_ids[visible] = meadow.ids_[base + j];
        }
        visible += keep[j];
      }
    }
    return visible;
  };

  if (visible_ids.size() < count) {
    const auto required = compact(false);
    if (required > visible_ids.size()) {
      return {required, {Error::capacity, "Visible grass ID buffer too small"}};
    }
  }
  return {compact(true)};
}

} // namespace wind::placement
