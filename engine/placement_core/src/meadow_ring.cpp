#include "geometry.hpp"
#include "surface.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>
#include <wind/placement/layout.hpp>
#include <wind/placement/meadow_packer.hpp>
#include <wind/placement/meadow_ring.hpp>
#include <wind/placement/path_spline.hpp>

namespace wind::placement {
namespace {

using nature::Error;
using nature::Status;
using world::Vec3;

constexpr std::uint32_t snapshot_side_m = 64;

std::uint64_t splitmix64(std::uint64_t x) noexcept {
  x += 0x9e3779b97f4a7c15ULL;
  x = (x ^ (x >> 30U)) * 0xbf58476d1ce4e5b9ULL;
  x = (x ^ (x >> 27U)) * 0x94d049bb133111ebULL;
  return x ^ (x >> 31U);
}

std::uint32_t mix32(std::uint32_t x) noexcept {
  x ^= x >> 16U;
  x *= 0x7feb352dU;
  x ^= x >> 15U;
  x *= 0x846ca68bU;
  return x ^ (x >> 16U);
}

std::uint32_t positive_mod(std::int32_t value, std::uint32_t modulus) noexcept {
  const auto m = static_cast<std::int64_t>(modulus);
  const auto rem = static_cast<std::int64_t>(value) % m;
  return static_cast<std::uint32_t>(rem < 0 ? rem + m : rem);
}

std::size_t snapshot_bin(float value_m) noexcept {
  return static_cast<std::size_t>(std::clamp(value_m + static_cast<float>(snapshot_side_m) * 0.5F,
                                             0.0F, static_cast<float>(snapshot_side_m) - 1.0F));
}

bool in_snapshot_footprint(float x_m, float y_m) noexcept {
  constexpr float half = static_cast<float>(snapshot_side_m) * 0.5F;
  return x_m >= -half && x_m < half && y_m >= -half && y_m < half;
}

} // namespace

struct MeadowStreamingRing::SnapshotSurface final : MeadowSurfaceQuery {
  struct Deck {
    detail::Point start, axis;
    double length{};
  };

  std::vector<world::Snapshot> cells{static_cast<std::size_t>(snapshot_side_m) * snapshot_side_m};
  std::vector<world::Lake> lakes;
  std::vector<PathSpline> paths;
  std::vector<Deck> decks;
  float shore_clearance_m{0.05F};
  std::uint32_t path_margin_mm{150};

  [[nodiscard]] Status build(const world::Snapshot& scene, std::span<const PathSpline> input_paths,
                             const GrassScatter& scatter) {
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
          return {Error::invalid_input, "Missing or invalid terrain faces"};
        }
        any = true;
        const auto [x0, x1] = std::minmax({p[i].x, p[j].x, p[k].x});
        const auto [y0, y1] = std::minmax({p[i].y, p[j].y, p[k].y});
        for (auto y = snapshot_bin(y0); y <= snapshot_bin(y1); ++y) {
          for (auto x = snapshot_bin(x0); x <= snapshot_bin(x1); ++x) {
            auto& mesh = patches[y * snapshot_side_m + x];
            if (!mesh) {
              mesh = std::make_shared<world::TerrainChunkMesh>();
              mesh->id = chunk->id;
            }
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
    if (!any) {
      return {Error::invalid_input, "Missing or invalid terrain faces"};
    }
    if (input_paths.empty()) {
      paths.resize(scene.paths.size());
      for (std::size_t i = 0; i < scene.paths.size(); ++i) {
        if (auto status = paths[i].build(scene, scene.paths[i]); !status) {
          return status;
        }
      }
    } else {
      for (std::size_t i = 0; i < scene.paths.size(); ++i) {
        if (!input_paths[i].matches_route(scene.paths[i])) {
          return {Error::invalid_input, "Stale grass path mask"};
        }
      }
      paths.assign(input_paths.begin(), input_paths.end());
    }
    lakes = scene.lakes;
    shore_clearance_m = scatter.shore_clearance_m;
    path_margin_mm = scatter.path_margin_mm;
    for (const auto& item : scene.placements) {
      if (item.prefab == "timber-bridge") {
        const auto a = detail::wide(item.position), ab = detail::wide(item.end) - a;
        const auto length = detail::length_xy(ab);
        if (!(length > 0)) {
          return {Error::invalid_input, "Missing bridge span"};
        }
        decks.push_back({a, ab * (1.0 / length), length});
      }
    }
    return {};
  }

  [[nodiscard]] std::optional<world::Hit> surface_below(std::int32_t /*tx*/, std::int32_t /*ty*/,
                                                        float x_m,
                                                        float y_m) const noexcept override {
    if (!in_snapshot_footprint(x_m, y_m)) {
      return std::nullopt;
    }
    return cells[snapshot_bin(y_m) * snapshot_side_m + snapshot_bin(x_m)].surface_below(
        {x_m, y_m, 64.0F}, 128.0F);
  }

  [[nodiscard]] bool excluded(std::int32_t /*tx*/, std::int32_t /*ty*/, std::int64_t x_mm,
                              std::int64_t y_mm, Vec3 point_m) const noexcept override {
    if (x_mm >= std::numeric_limits<int>::min() && x_mm <= std::numeric_limits<int>::max() &&
        y_mm >= std::numeric_limits<int>::min() && y_mm <= std::numeric_limits<int>::max()) {
      const auto xi = static_cast<int>(x_mm);
      const auto yi = static_cast<int>(y_mm);
      for (const auto& path : paths) {
        if (path.excludes_vegetation(xi, yi, path_margin_mm)) {
          return true;
        }
      }
    }
    for (const auto& lake : lakes) {
      const double dx = static_cast<double>(point_m.x) - lake.center.x;
      const double dy = static_cast<double>(point_m.y) - lake.center.y;
      if (static_cast<double>(point_m.z) - lake.center.z <= shore_clearance_m &&
          dx * dx + dy * dy <= static_cast<double>(lake.radius) * lake.radius) {
        return true;
      }
    }
    const double margin = static_cast<double>(path_margin_mm) * 0.001;
    for (const auto& deck : decks) {
      const auto v = detail::wide(point_m) - deck.start;
      const auto along = detail::dot_xy(v, deck.axis);
      const auto across = v.y * deck.axis.x - v.x * deck.axis.y;
      if (along >= -margin && along <= deck.length + margin &&
          std::abs(across) <= deck_half_width_m + margin) {
        return true;
      }
    }
    return false;
  }
};

MeadowStreamingRing::MeadowStreamingRing() noexcept = default;
MeadowStreamingRing::~MeadowStreamingRing() = default;
MeadowStreamingRing::MeadowStreamingRing(MeadowStreamingRing&&) noexcept = default;
MeadowStreamingRing& MeadowStreamingRing::operator=(MeadowStreamingRing&&) noexcept = default;

std::uint32_t MeadowStreamingRing::cell_seed(std::int64_t gx, std::int64_t gy,
                                             std::uint32_t scatter_seed) noexcept {
  const auto ux = static_cast<std::uint64_t>(gx);
  const auto uy = static_cast<std::uint64_t>(gy);
  const auto h = splitmix64(ux * 0x9e3779b97f4a7c15ULL ^
                            splitmix64(uy * 0xbf58476d1ce4e5b9ULL ^ scatter_seed));
  return static_cast<std::uint32_t>(h ^ (h >> 32U));
}

bool MeadowStreamingRing::valid_config(const MeadowRingConfig& config) noexcept {
  if (!std::isfinite(config.tile_size_m) || config.tile_size_m < 1.0F ||
      config.tile_size_m > 32.0F || config.tiles_per_axis < 2 || config.tiles_per_axis > 32 ||
      (config.tiles_per_axis & 1U) != 0U || config.strata_per_tile == 0 ||
      config.strata_per_tile > 128 ||
      static_cast<std::uint64_t>(config.tiles_per_axis) * config.strata_per_tile > 1024ULL ||
      !std::isfinite(config.hysteresis_m) || config.hysteresis_m < 0.0F ||
      config.hysteresis_m >= 0.5F * config.tile_size_m || !std::isfinite(config.fade_start_m) ||
      !std::isfinite(config.fade_end_m) || config.fade_start_m < 0.0F || config.fade_end_m < 0.0F ||
      !(config.scatter.min_normal_z >= 0.0F && config.scatter.min_normal_z <= 1.0F) ||
      !(config.scatter.height_m >= 0.01F && config.scatter.height_m <= 5.0F) ||
      !std::isfinite(config.scatter.shore_clearance_m) || config.scatter.shore_clearance_m < 0.0F) {
    return false;
  }
  if (config.fade_end_m > 0.0F) {
    const float edge = config.min_edge_distance_m();
    if (!(config.fade_start_m < config.fade_end_m && config.fade_end_m <= edge + 1.0e-4F)) {
      return false;
    }
  }
  return true;
}

std::size_t MeadowStreamingRing::slot_index(std::int32_t tx, std::int32_t ty) const noexcept {
  const auto sx = positive_mod(tx, config_.tiles_per_axis);
  const auto sy = positive_mod(ty, config_.tiles_per_axis);
  return static_cast<std::size_t>(sy) * config_.tiles_per_axis + sx;
}

void MeadowStreamingRing::populate_tile(TileSlot& slot, std::int32_t tx, std::int32_t ty,
                                        const MeadowSurfaceQuery& query) noexcept {
  slot.roots.clear();
  slot.tx = tx;
  slot.ty = ty;
  slot.valid = true;
  const auto strata = config_.strata_per_tile;
  const auto tile_mm = static_cast<std::int64_t>(std::llround(config_.tile_size_m * 1000.0));
  const auto base_x_mm = static_cast<std::int64_t>(tx) * tile_mm;
  const auto base_y_mm = static_cast<std::int64_t>(ty) * tile_mm;
  for (std::uint32_t ly = 0; ly < strata; ++ly) {
    const auto gy = static_cast<std::int64_t>(ty) * strata + ly;
    const auto y_lo = static_cast<std::int64_t>(ly) * tile_mm / strata;
    const auto y_hi = static_cast<std::int64_t>(ly + 1U) * tile_mm / strata;
    const auto y_span = std::max<std::int64_t>(1, y_hi - y_lo);
    for (std::uint32_t lx = 0; lx < strata; ++lx) {
      const auto gx = static_cast<std::int64_t>(tx) * strata + lx;
      const auto x_lo = static_cast<std::int64_t>(lx) * tile_mm / strata;
      const auto x_hi = static_cast<std::int64_t>(lx + 1U) * tile_mm / strata;
      const auto x_span = std::max<std::int64_t>(1, x_hi - x_lo);
      const auto seed = cell_seed(gx, gy, config_.scatter.seed);
      const auto rx = static_cast<std::int64_t>(mix32(seed + 1U)) % x_span;
      const auto ry = static_cast<std::int64_t>(mix32(seed + 2U)) % y_span;
      const auto x_mm = base_x_mm + x_lo + rx;
      const auto y_mm = base_y_mm + y_lo + ry;
      const float x_m = static_cast<float>(static_cast<double>(x_mm) * 0.001);
      const float y_m = static_cast<float>(static_cast<double>(y_mm) * 0.001);
      const auto hit = query.surface_below(tx, ty, x_m, y_m);
      if (!hit || hit->normal.z <= 0.0F || hit->normal.z < config_.scatter.min_normal_z ||
          query.excluded(tx, ty, x_mm, y_mm, hit->position)) {
        continue;
      }
      const float yaw =
          static_cast<float>(seed >> 8U) * (2.0F * std::numbers::pi_v<float> / 16777216.0F);
      slot.roots.push_back({hit->position, yaw, hit->normal, seed, ly * strata + lx});
    }
  }
  ++tiles_built_;
}

void MeadowStreamingRing::repack(MeadowInstancePacker& target) noexcept {
  target.begin_ring_pack();
  const auto n = config_.tiles_per_axis;
  const auto tile_cells = config_.strata_per_tile * config_.strata_per_tile;
  const float blade_len = config_.scatter.height_m;
  for (std::uint32_t ry = 0; ry < n; ++ry) {
    const auto ty = origin_ty_ + static_cast<std::int32_t>(ry);
    for (std::uint32_t rx = 0; rx < n; ++rx) {
      const auto tx = origin_tx_ + static_cast<std::int32_t>(rx);
      const auto& slot = tiles_[slot_index(tx, ty)];
      const auto tile_base_id = 1U + (ry * n + rx) * tile_cells;
      for (const auto& root : slot.roots) {
        target.push_ring_instance({.anchor_m = root.anchor_m,
                                   .yaw_rad = root.yaw_rad,
                                   .normal = root.normal,
                                   .height_m = blade_len,
                                   .variation_seed = root.variation_seed,
                                   .instance_id = tile_base_id + root.local_cell});
      }
    }
  }
  active_instances_ = static_cast<std::uint32_t>(target.instances().size());
}

Status MeadowStreamingRing::init(const world::Snapshot& scene, std::span<const PathSpline> paths,
                                 MeadowRingConfig config, MeadowInstancePacker& target,
                                 Vec3 initial_eye) noexcept try {
  if (!valid_config(config) || !detail::valid_lakes(scene) ||
      (!paths.empty() && paths.size() < scene.paths.size()) ||
      std::ranges::any_of(paths, [](const auto& path) { return path.samples().empty(); })) {
    return {Error::invalid_input, "Invalid meadow streaming ring configuration"};
  }
  auto surface = std::make_unique<SnapshotSurface>();
  if (auto status = surface->build(scene, paths, config.scatter); !status) {
    return status;
  }
  MeadowStreamingRing next;
  next.snapshot_surface_ = std::move(surface);
  auto status = next.init_external(config, target, *next.snapshot_surface_, initial_eye);
  if (!status) {
    return status;
  }
  *this = std::move(next);
  return {};
} catch (...) {
  return {Error::initialization, "Could not allocate meadow streaming ring"};
}

Status MeadowStreamingRing::init_external(MeadowRingConfig config, MeadowInstancePacker& target,
                                          const MeadowSurfaceQuery& query,
                                          Vec3 initial_eye) noexcept try {
  if (!valid_config(config) || !detail::finite(initial_eye)) {
    return {Error::invalid_input, "Invalid meadow streaming ring configuration"};
  }
  auto owned_surface = std::move(snapshot_surface_);
  MeadowStreamingRing next;
  next.config_ = config;
  next.snapshot_surface_ = std::move(owned_surface);
  const auto tile_count = static_cast<std::size_t>(config.tiles_per_axis) * config.tiles_per_axis;
  const auto tile_cap = static_cast<std::size_t>(config.strata_per_tile) * config.strata_per_tile;
  next.tiles_.resize(tile_count);
  for (auto& slot : next.tiles_) {
    slot.roots.reserve(tile_cap);
  }
  const auto half_tiles = static_cast<std::int32_t>(config.tiles_per_axis / 2U);
  const double inv_tile = 1.0 / static_cast<double>(config.tile_size_m);
  next.origin_tx_ =
      static_cast<std::int32_t>(std::floor(initial_eye.x * inv_tile + 0.5)) - half_tiles;
  next.origin_ty_ =
      static_cast<std::int32_t>(std::floor(initial_eye.y * inv_tile + 0.5)) - half_tiles;
  target.reserve_fixed(config.max_instances(), config.scatter.height_m,
                       {config.fade_start_m, config.fade_end_m});
  for (std::uint32_t ry = 0; ry < config.tiles_per_axis; ++ry) {
    const auto ty = next.origin_ty_ + static_cast<std::int32_t>(ry);
    for (std::uint32_t rx = 0; rx < config.tiles_per_axis; ++rx) {
      const auto tx = next.origin_tx_ + static_cast<std::int32_t>(rx);
      next.populate_tile(next.tiles_[next.slot_index(tx, ty)], tx, ty, query);
    }
  }
  next.repack(target);
  next.initialized_ = true;
  *this = std::move(next);
  return {};
} catch (...) {
  return {Error::initialization, "Could not allocate meadow streaming ring"};
}

Status MeadowStreamingRing::update(Vec3 camera_m, MeadowInstancePacker& target) noexcept {
  if (!initialized_ || !snapshot_surface_) {
    return {Error::initialization, "Streaming ring has no attached snapshot surface"};
  }
  return update(camera_m, *snapshot_surface_, target);
}

Status MeadowStreamingRing::update(Vec3 camera_m, const MeadowSurfaceQuery& query,
                                   MeadowInstancePacker& target) noexcept {
  if (!initialized_ || !detail::finite(camera_m)) {
    return {Error::invalid_input, "Uninitialized streaming ring or non-finite camera"};
  }
  const double tile = static_cast<double>(config_.tile_size_m);
  const double half_span = 0.5 * static_cast<double>(config_.tiles_per_axis) * tile;
  const double deadband = 0.5 * tile + static_cast<double>(config_.hysteresis_m);
  const auto shift_axis = [&](std::int32_t origin, double cam) {
    const double center = static_cast<double>(origin) * tile + half_span;
    const double delta = cam - center;
    if (std::abs(delta) <= deadband) {
      return origin;
    }
    const auto half_tiles = static_cast<std::int32_t>(config_.tiles_per_axis / 2U);
    return static_cast<std::int32_t>(std::floor(cam / tile + 0.5)) - half_tiles;
  };
  const auto next_tx = shift_axis(origin_tx_, static_cast<double>(camera_m.x));
  const auto next_ty = shift_axis(origin_ty_, static_cast<double>(camera_m.y));
  if (next_tx == origin_tx_ && next_ty == origin_ty_) {
    return {};
  }
  origin_tx_ = next_tx;
  origin_ty_ = next_ty;
  ++ring_shifts_;
  const auto n = config_.tiles_per_axis;
  for (std::uint32_t ry = 0; ry < n; ++ry) {
    const auto ty = origin_ty_ + static_cast<std::int32_t>(ry);
    for (std::uint32_t rx = 0; rx < n; ++rx) {
      const auto tx = origin_tx_ + static_cast<std::int32_t>(rx);
      auto& slot = tiles_[slot_index(tx, ty)];
      if (slot.valid && slot.tx == tx && slot.ty == ty) {
        ++tiles_reused_;
        continue;
      }
      populate_tile(slot, tx, ty, query);
    }
  }
  repack(target);
  return {};
}

MeadowRingStats MeadowStreamingRing::stats() const noexcept {
  const auto max_inst = config_.max_instances();
  std::size_t tile_bytes = tiles_.capacity() * sizeof(TileSlot);
  for (const auto& slot : tiles_) {
    tile_bytes += slot.roots.capacity() * sizeof(TileRoot);
  }
  const std::size_t packer_bytes =
      max_inst * (sizeof(PackedGrassInstance) + 5 * sizeof(float) + 3 * sizeof(std::uint32_t));
  return {.origin_tx = origin_tx_,
          .origin_ty = origin_ty_,
          .tiles_per_axis = config_.tiles_per_axis,
          .max_instances = static_cast<std::uint32_t>(max_inst),
          .active_instances = active_instances_,
          .tiles_built = tiles_built_,
          .tiles_reused = tiles_reused_,
          .ring_shifts = ring_shifts_,
          .fixed_cpu_bytes = tile_bytes + packer_bytes,
          .fixed_gpu_instance_bytes = max_inst * sizeof(PackedGrassInstance)};
}

} // namespace wind::placement
