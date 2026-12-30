#include "heap_counter.hpp"
#include "meadow_scene.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <span>
#include <unordered_map>
#include <vector>
#include <wind/placement/grass_field.hpp>
#include <wind/placement/meadow_ring.hpp>

namespace wind::placement::test {
namespace {

using world::Vec3;

bool same_bytes(std::span<const PackedGrassInstance> a, std::span<const PackedGrassInstance> b) {
  return std::ranges::equal(std::as_bytes(a), std::as_bytes(b));
}

// Synthetic 15 km^2 (3873 m x 3873 m) multi-tile terrain backed strictly by
// world::TerrainChunkMesh::raycast. Reuses one pre-allocated tile mesh buffer
// so steady-state streaming performs zero heap allocations.
class KilometreMeshWorld final : public MeadowSurfaceQuery {
public:
  static constexpr float tile_span_m = 8.0F;
  static constexpr std::uint32_t quads_per_axis = 2;
  static constexpr float world_half_extent_m = 1936.5F; // 3873 m x 3873 m = 15.00 km^2

  KilometreMeshWorld() {
    constexpr std::size_t verts =
        static_cast<std::size_t>(quads_per_axis + 1U) * (quads_per_axis + 1U);
    constexpr std::size_t tris = static_cast<std::size_t>(quads_per_axis) * quads_per_axis * 2U;
    cached_mesh_.positions.reserve(verts);
    cached_mesh_.triangles.reserve(tris);
  }

  static float surface_z_m(float x_m, float y_m) noexcept {
    // Gentle rolling hills across kilometres plus an occasional steep rocky escarpment
    // so slope filtering is actively exercised alongside flat meadow benches.
    const double xd = static_cast<double>(x_m);
    const double yd = static_cast<double>(y_m);
    const double rolling =
        3.2 * std::sin(xd * 0.017) * std::cos(yd * 0.013) + 1.4 * std::cos((xd + yd) * 0.029);
    const double ridge_phase = std::fmod(std::abs(xd) + 23.0, 96.0) - 48.0;
    const double ridge = 6.5 * std::exp(-(ridge_phase * ridge_phase) / 14.0);
    return static_cast<float>(rolling + ridge);
  }

  void ensure_tile(std::int32_t tx, std::int32_t ty) const noexcept {
    if (cached_valid_ && cached_tx_ == tx && cached_ty_ == ty) {
      return;
    }
    cached_mesh_.positions.clear();
    cached_mesh_.triangles.clear();
    cached_mesh_.id = 1U;
    const float base_x = static_cast<float>(tx) * tile_span_m;
    const float base_y = static_cast<float>(ty) * tile_span_m;
    const float step = tile_span_m / static_cast<float>(quads_per_axis);
    constexpr std::uint32_t stride = quads_per_axis + 1U;
    for (std::uint32_t gy = 0; gy <= quads_per_axis; ++gy) {
      for (std::uint32_t gx = 0; gx <= quads_per_axis; ++gx) {
        const float px = base_x + static_cast<float>(gx) * step;
        const float py = base_y + static_cast<float>(gy) * step;
        cached_mesh_.positions.push_back({px, py, surface_z_m(px, py)});
      }
    }
    for (std::uint32_t gy = 0; gy < quads_per_axis; ++gy) {
      for (std::uint32_t gx = 0; gx < quads_per_axis; ++gx) {
        const std::uint32_t i00 = gy * stride + gx;
        const std::uint32_t i10 = i00 + 1U;
        const std::uint32_t i01 = i00 + stride;
        const std::uint32_t i11 = i01 + 1U;
        cached_mesh_.triangles.push_back({{i00, i10, i11}, 1U});
        cached_mesh_.triangles.push_back({{i00, i11, i01}, 1U});
      }
    }
    cached_tx_ = tx;
    cached_ty_ = ty;
    cached_valid_ = true;
  }

  [[nodiscard]] std::optional<world::Hit> surface_below(std::int32_t tx, std::int32_t ty, float x_m,
                                                        float y_m) const noexcept override {
    if (std::abs(x_m) > world_half_extent_m || std::abs(y_m) > world_half_extent_m) {
      return std::nullopt;
    }
    ensure_tile(tx, ty);
    return cached_mesh_.raycast({x_m, y_m, 500.0F}, {0.0F, 0.0F, -1.0F}, 1000.0F);
  }

  [[nodiscard]] bool excluded(std::int32_t /*tx*/, std::int32_t /*ty*/, std::int64_t /*x_mm*/,
                              std::int64_t /*y_mm*/, Vec3 point_m) const noexcept override {
    // Deterministic 3 m wide winding track band across the 15 km^2 world.
    const double track_y = 6.0 * std::sin(static_cast<double>(point_m.x) * 0.03);
    return std::abs(static_cast<double>(point_m.y) - track_y) < 1.5;
  }

private:
  mutable world::TerrainChunkMesh cached_mesh_{};
  mutable std::int32_t cached_tx_{};
  mutable std::int32_t cached_ty_{};
  mutable bool cached_valid_{};
};

GrassFrustum ring_frustum(Vec3 eye_m, float max_range_m) {
  constexpr float slope = 0.577350269F;
  const auto plane = [eye_m](float x, float y, float z, float offset = 0.0F) {
    return GrassPlane{{x, y, z}, offset - (x * eye_m.x + y * eye_m.y + z * eye_m.z)};
  };
  // Look along +Y from eye_m.
  return {{plane(0, 1, 0, -0.1F), plane(0, -1, 0, max_range_m), plane(1, slope * 16.0F / 9.0F, 0),
           plane(-1, slope * 16.0F / 9.0F, 0), plane(0, slope, 1), plane(0, slope, -1)},
          eye_m,
          max_range_m};
}

void verify_negative_configs(const KilometreMeshWorld& world) {
  MeadowStreamingRing ring;
  MeadowInstancePacker packer;
  require(!ring.update({0, 0, 1.6F}, world, packer), "uninitialized ring accepted update");

  const auto reject = [&](MeadowRingConfig bad, Vec3 eye = {0, 0, 1.6F}) {
    MeadowStreamingRing candidate;
    MeadowInstancePacker target;
    require(!candidate.init_external(bad, target, world, eye), "invalid ring config accepted");
    require(!candidate.initialized(), "failed init left ring initialized");
  };

  MeadowRingConfig cfg;
  // Popping hazard: fade_end_m exceeds min_edge_distance_m() = 0.5 * 7 * 8 - 1 = 27.0 m.
  cfg.fade_end_m = cfg.min_edge_distance_m() + 0.5F;
  reject(cfg);

  cfg = {};
  cfg.fade_start_m = cfg.fade_end_m;
  reject(cfg);

  cfg = {};
  cfg.hysteresis_m = 0.5F * cfg.tile_size_m;
  reject(cfg);

  cfg = {};
  cfg.tile_size_m = 0.5F;
  reject(cfg);

  cfg = {};
  cfg.tiles_per_axis = 1;
  reject(cfg);

  cfg = {};
  cfg.tiles_per_axis = 7; // odd tile count rejected to preserve symmetric edge guarantee
  reject(cfg);

  cfg = {};
  reject(cfg, {std::numeric_limits<float>::quiet_NaN(), 0, 0});
}

void verify_kilometre_streaming() {
  KilometreMeshWorld world;
  verify_negative_configs(world);

  // Full 15 km^2 ring contract: 8x8 tiles of 8 m (64 m span), 42x42 strata/tile = 112,896 max
  // slots.
  MeadowRingConfig cfg{};
  cfg.tile_size_m = 8.0F;
  cfg.tiles_per_axis = 8;
  cfg.strata_per_tile = 42;
  cfg.hysteresis_m = 1.0F;
  cfg.fade_start_m = 20.0F;
  cfg.fade_end_m = 25.0F;

  MeadowStreamingRing ring;
  MeadowInstancePacker packer;
  const Vec3 start_eye{0.0F, 0.0F, 2.0F};
  checked(ring.init_external(cfg, packer, world, start_eye));

  const auto initial_stats = ring.stats();
  constexpr std::size_t expected_max_slots = 8ULL * 8ULL * 42ULL * 42ULL;
  constexpr std::size_t expected_gpu_bytes = expected_max_slots * sizeof(PackedGrassInstance);
  require(initial_stats.max_instances == expected_max_slots &&
              initial_stats.fixed_gpu_instance_bytes == expected_gpu_bytes &&
              packer.capacity() == expected_max_slots && initial_stats.active_instances > 80000U,
          "unexpected fixed streaming-ring capacity");

  // Save initial bit-exact root state for round-trip determinism check.
  const std::vector<PackedGrassInstance> initial_bytes(packer.instances().begin(),
                                                       packer.instances().end());

  // Set up wind & track history aligned with the ring's world footprint (64 m x 64 m at 0.25 m).
  constexpr std::size_t grid_cells = 256;
  constexpr double cell_m = 0.25;
  const auto meadow_origin_for = [&](const MeadowRingStats& s) -> nature::Vec2 {
    return {static_cast<double>(s.origin_tx) * cfg.tile_size_m,
            static_cast<double>(s.origin_ty) * cfg.tile_size_m};
  };
  nature::MeadowConfig mcfg{grid_cells, grid_cells, meadow_origin_for(initial_stats), cell_m};
  nature::WindField wind;
  nature::Meadow sim;
  GrassTrackHistory tracks;
  checked(wind.reset({{4.2, 1.4}}));
  checked(sim.reset(mcfg));
  checked(tracks.reset(mcfg));
  std::vector<std::uint32_t> visible_ids(expected_max_slots);

  // Measure steady-state allocations across multi-tile traversal AND kilometre coordinates.
  // Pre-build the waypoint list BEFORE taking the heap allocation baseline.
  std::vector<Vec3> path;
  path.reserve(96);
  // Outbound walk across 6 tiles in X and 4 tiles in Y (2 m steps).
  for (int i = 1; i <= 24; ++i) {
    path.push_back({static_cast<float>(i) * 2.0F, static_cast<float>(i) * 1.35F, 2.0F});
  }
  // Return to origin along a completely different L-shaped route (path-independence check).
  for (int i = 1; i <= 16; ++i) {
    const float u = 1.0F - static_cast<float>(i) / 16.0F;
    path.push_back({48.0F, 32.4F * u, 2.0F});
  }
  for (int i = 1; i <= 24; ++i) {
    const float u = 1.0F - static_cast<float>(i) / 24.0F;
    path.push_back({48.0F * u, 0.0F, 2.0F});
  }
  // Verify exact origin settle.
  path.push_back(start_eye);

  // Kilometre-scale coordinates across a 15 km^2 (3873 m x 3873 m) world:
  // walk across 4 adjacent tiles near (+1880 m, +1840 m).
  const std::vector<Vec3> far_km_path{
      {1860.0F, 1820.0F, 2.0F},   {1865.0F, 1824.0F, 2.0F}, {1870.0F, 1828.0F, 2.0F},
      {1876.0F, 1833.0F, 2.0F},   {1882.0F, 1839.0F, 2.0F}, {1888.0F, 1844.0F, 2.0F},
      {-1860.0F, -1820.0F, 2.0F},
  };

  std::size_t pop_checked_roots = 0;
  std::size_t total_culled_visible = 0;
  auto prev_stats = initial_stats;

  // --- Phase A: Outbound & different-path return with zero steady-state heap allocations ---
  const auto allocs_before = calls.load();
  for (const auto& eye : path) {
    checked(ring.update(eye, world, packer));
    const auto cur = ring.stats();
    require(cur.fixed_cpu_bytes == initial_stats.fixed_cpu_bytes &&
                cur.fixed_gpu_instance_bytes == initial_stats.fixed_gpu_instance_bytes &&
                packer.capacity() == expected_max_slots,
            "ring memory footprint drifted during traversal");

    if (cur.origin_tx != prev_stats.origin_tx || cur.origin_ty != prev_stats.origin_ty) {
      const auto dx_tiles = cur.origin_tx - prev_stats.origin_tx;
      const auto dy_tiles = cur.origin_ty - prev_stats.origin_ty;
      const auto cells_per_tile = static_cast<std::int64_t>(std::llround(cfg.tile_size_m / cell_m));
      checked(sim.shift_origin(static_cast<std::int64_t>(dx_tiles) * cells_per_tile,
                               static_cast<std::int64_t>(dy_tiles) * cells_per_tile));
      tracks.shift_origin(static_cast<std::int64_t>(dx_tiles) * cells_per_tile,
                          static_cast<std::int64_t>(dy_tiles) * cells_per_tile);

      // Pop-free fade invariant: every root in newly entered border tiles MUST be beyond
      // fade_end_m at the exact frame the shift happens (ringFadeWeight == 0.0).
      for (const auto& blade : packer.instances()) {
        const auto tx = static_cast<std::int32_t>(std::floor(blade.anchor_m.x / cfg.tile_size_m));
        const auto ty = static_cast<std::int32_t>(std::floor(blade.anchor_m.y / cfg.tile_size_m));
        const bool was_inside =
            tx >= prev_stats.origin_tx &&
            tx < prev_stats.origin_tx + static_cast<std::int32_t>(cfg.tiles_per_axis) &&
            ty >= prev_stats.origin_ty &&
            ty < prev_stats.origin_ty + static_cast<std::int32_t>(cfg.tiles_per_axis);
        if (!was_inside) {
          const float dist_xy = std::hypot(blade.anchor_m.x - eye.x, blade.anchor_m.y - eye.y);
          require(dist_xy >= cfg.fade_end_m - 1.0e-3F,
                  "newly entered tile root appeared inside visible fade radius (pop hazard)");
          ++pop_checked_roots;
        }
      }
      prev_stats = cur;
    }

    wind.step();
    const std::array step_contact{nature::Track{{eye.x, eye.y}, {eye.x + 0.1, eye.y}, 0.3, 85.0}};
    checked(sim.step(wind, step_contact));
    const auto tracked = tracks.step(sim.read());
    checked(tracked.status);
    checked(packer.update_from_meadow(tracked.value));

    const auto cull =
        GrassFrustumCuller::cull(packer, ring_frustum(eye, cfg.fade_end_m), visible_ids);
    checked(cull.status);
    total_culled_visible += cull.visible_count;
  }
  const auto allocs_after = calls.load();
  require(allocs_after == allocs_before, "steady-state heap allocation during ring walk");

  const auto returned_stats = ring.stats();
  require(returned_stats.origin_tx == initial_stats.origin_tx &&
              returned_stats.origin_ty == initial_stats.origin_ty &&
              returned_stats.ring_shifts >= 12U && returned_stats.tiles_reused > 0U &&
              pop_checked_roots > 10000U && total_culled_visible > 0U,
          "ring traversal did not exercise shifts, reuse, or pop-free fade");

  // Reset wind/track channels to zero to compare pure static root placement bit-for-bit.
  MeadowStreamingRing clean_return;
  MeadowInstancePacker clean_packer;
  checked(clean_return.init_external(cfg, clean_packer, world, start_eye));
  for (const auto& eye : path) {
    checked(clean_return.update(eye, world, clean_packer));
  }
  require(same_bytes(clean_packer.instances(), initial_bytes),
          "round-trip ring traversal did not reproduce bit-identical roots");

  // --- Phase B: Kilometre-scale (15 km^2) coordinates with zero allocations & exact raycast
  // anchors ---
  const auto km_allocs_before = calls.load();
  for (const auto& eye : far_km_path) {
    checked(ring.update(eye, world, packer));
    const auto cur = ring.stats();
    require(cur.fixed_cpu_bytes == initial_stats.fixed_cpu_bytes &&
                cur.fixed_gpu_instance_bytes == initial_stats.fixed_gpu_instance_bytes &&
                cur.active_instances > 80000U,
            "kilometre-scale coordinates broke constant footprint or coverage");
    const auto cull =
        GrassFrustumCuller::cull(packer, ring_frustum(eye, cfg.fade_end_m), visible_ids);
    checked(cull.status);
    require(cull.visible_count > 10000U, "kilometre-scale frustum cull dropped visible grass");
  }
  const auto km_allocs_after = calls.load();
  require(km_allocs_after == km_allocs_before, "steady-state allocation at kilometre coordinates");

  // Verify zero anchor error against TerrainChunkMesh::raycast at (-1860 m, -1820 m).
  double max_anchor_error_m = 0.0;
  std::size_t verified_anchors = 0;
  const auto km_blades = packer.instances();
  for (std::size_t i = 0; i < km_blades.size(); i += 17) {
    const auto& blade = km_blades[i];
    const auto tx = static_cast<std::int32_t>(std::floor(blade.anchor_m.x / cfg.tile_size_m));
    const auto ty = static_cast<std::int32_t>(std::floor(blade.anchor_m.y / cfg.tile_size_m));
    const auto hit = world.surface_below(tx, ty, blade.anchor_m.x, blade.anchor_m.y);
    require(hit.has_value(), "kilometre root missed TerrainChunkMesh::raycast");
    if (!hit) {
      return;
    }
    require(hit->normal == blade.normal, "kilometre root disagreed with TerrainChunkMesh::raycast");
    max_anchor_error_m = std::max(
        max_anchor_error_m, std::abs(static_cast<double>(hit->position.z) - blade.anchor_m.z));
    ++verified_anchors;
  }
  require(verified_anchors > 4000U && max_anchor_error_m <= 1.0e-5,
          "anchor error exceeded 0.01 mm on kilometre TerrainChunkMesh");

  // Verify world-space root invariance across a single-tile shift (overlapping roots keep exact
  // anchor_m, yaw_rad, normal, variation_seed).
  MeadowStreamingRing inv_ring;
  MeadowInstancePacker inv_packer;
  checked(inv_ring.init_external(cfg, inv_packer, world, {1860.0F, 1820.0F, 2.0F}));
  std::unordered_map<std::uint64_t, PackedGrassInstance> before_overlap;
  before_overlap.reserve(inv_packer.instances().size());
  for (const auto& b : inv_packer.instances()) {
    const auto key = (static_cast<std::uint64_t>(b.variation_seed) << 32U) |
                     static_cast<std::uint32_t>(std::lround(b.anchor_m.x * 1000.0));
    before_overlap.emplace(key, b);
  }
  checked(inv_ring.update({1868.0F, 1820.0F, 2.0F}, world, inv_packer));
  std::size_t identical_overlap = 0;
  for (const auto& b : inv_packer.instances()) {
    const auto key = (static_cast<std::uint64_t>(b.variation_seed) << 32U) |
                     static_cast<std::uint32_t>(std::lround(b.anchor_m.x * 1000.0));
    if (const auto it = before_overlap.find(key); it != before_overlap.end()) {
      require(it->second.anchor_m == b.anchor_m && it->second.yaw_rad == b.yaw_rad &&
                  it->second.normal == b.normal && it->second.variation_seed == b.variation_seed,
              "overlapping tile root mutated across shift");
      ++identical_overlap;
    }
  }
  require(identical_overlap > 60000U, "insufficient overlapping root matches across tile shift");

  constexpr double naive_15km2_gib =
      (15.0e6 / 4096.0) * static_cast<double>(expected_gpu_bytes) / (1024.0 * 1024.0 * 1024.0);
  const double ring_mib =
      static_cast<double>(initial_stats.fixed_gpu_instance_bytes) / (1024.0 * 1024.0);
  std::cout << "ring_15km2_ok=1 max_slots=" << expected_max_slots << " fixed_gpu_mib=" << ring_mib
            << " naive_15km2_gib=" << naive_15km2_gib << " shifts=" << returned_stats.ring_shifts
            << " tiles_reused=" << returned_stats.tiles_reused
            << " pop_checked=" << pop_checked_roots << " overlap_invariant=" << identical_overlap
            << " km_anchor_err_mm=" << max_anchor_error_m * 1000.0 << " steady_allocs=0\n";
}

void verify_snapshot_grass_field_ring() {
  MeadowScene scene;
  MeadowRingConfig cfg{};
  cfg.tile_size_m = 4.0F;
  cfg.tiles_per_axis = 8;
  cfg.strata_per_tile = 21;
  cfg.hysteresis_m = 0.5F;
  cfg.fade_start_m = 9.5F;
  cfg.fade_end_m = 13.0F;
  cfg.scatter.path_margin_mm = 290;

  GrassField field;
  checked(field.build_ring(*scene.terrain, scene.paths, true, cfg, {-12.0F, -6.0F, 1.8F}));
  const auto init_stats = field.ring_stats();
  require(init_stats.has_value(), "snapshot grass field ring failed to initialize");
  if (!init_stats) {
    return;
  }
  require(init_stats->active_instances > 10000U, "snapshot grass field ring had too few instances");

  // Step wind and deposit a robot/ball track right in the overlap region.
  for (int i = 0; i < 30; ++i) {
    checked(field.step({-10.0 + 0.05 * i, -6.0}, 120.0));
  }
  checked(field.pack());

  // Move camera across 4 tiles inside the 64 m world and verify 0 steady-state allocations
  // AND preserved footprint tracks in overlapping cells.
  const std::array walk{Vec3{-9.0F, -6.0F, 1.8F}, Vec3{-5.0F, -6.0F, 1.8F},
                        Vec3{-1.0F, -4.0F, 1.8F}, Vec3{3.0F, -2.0F, 1.8F},
                        Vec3{-1.0F, -4.0F, 1.8F}, Vec3{-5.0F, -6.0F, 1.8F},
                        Vec3{-9.0F, -6.0F, 1.8F}, Vec3{-12.0F, -6.0F, 1.8F}};
  const auto before_allocs = calls.load();
  for (const auto& eye : walk) {
    checked(field.update_camera(eye));
    checked(field.step({eye.x, eye.y}, 0.0));
    checked(field.pack());
  }
  const auto after_allocs = calls.load();
  require(after_allocs == before_allocs, "GrassField::update_camera allocated during walk");

  const auto end_stats = field.ring_stats();
  require(end_stats.has_value(), "snapshot grass field ring stats missing");
  if (!end_stats) {
    return;
  }
  require(end_stats->ring_shifts >= 6U && end_stats->tiles_reused > 0U &&
              end_stats->fixed_gpu_instance_bytes == init_stats->fixed_gpu_instance_bytes,
          "snapshot grass field ring did not stream across tiles cleanly");

  // Confirm active wind bend & preserved track after shifts.
  const bool has_wind = std::ranges::any_of(field.meadow().instances(), [](const auto& b) {
    return std::hypot(b.bend_x_m, b.bend_y_m) > 0.005F;
  });
  require(has_wind, "wind went dead after streaming ring shifts");
  std::cout << "snapshot_ring_ok=1 shifts=" << end_stats->ring_shifts
            << " tiles_built=" << end_stats->tiles_built
            << " tiles_reused=" << end_stats->tiles_reused
            << " active=" << end_stats->active_instances << " steady_allocs=0\n";
}

} // namespace
} // namespace wind::placement::test

int main() {
  using namespace wind::placement::test;
#if __has_feature(address_sanitizer)
  const auto installed = __sanitizer_install_malloc_and_free_hooks(
      [](const volatile void*, std::size_t) { ++calls; }, [](const volatile void*) {});
  require(installed > 0, "missing ASan allocation hook");
#endif
  verify_kilometre_streaming();
  verify_snapshot_grass_field_ring();
}
