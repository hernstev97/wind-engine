#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>
#include <wind/nature/types.hpp>
#include <wind/placement/meadow_types.hpp>
#include <wind/world/terrain.hpp>

namespace wind::world {
struct Snapshot;
}

namespace wind::placement {

class MeadowInstancePacker;
class PathSpline;

// Surface query boundary backed exclusively by world::TerrainChunkMesh raycasts.
class MeadowSurfaceQuery {
public:
  virtual ~MeadowSurfaceQuery() = default;
  [[nodiscard]] virtual std::optional<world::Hit>
  surface_below(std::int32_t tx, std::int32_t ty, float x_m, float y_m) const noexcept = 0;
  [[nodiscard]] virtual bool excluded(std::int32_t tx, std::int32_t ty, std::int64_t x_mm,
                                      std::int64_t y_mm, world::Vec3 point_m) const noexcept = 0;
};

// Fixed-footprint toroidal camera-near meadow clipmap. Memory usage is O(1) with
// respect to world area, enabling multi-square-kilometre landscapes without heap
// allocations or VRAM drift during steady-state traversal.
class MeadowStreamingRing {
public:
  MeadowStreamingRing() noexcept;
  ~MeadowStreamingRing();
  MeadowStreamingRing(const MeadowStreamingRing&) = delete;
  MeadowStreamingRing& operator=(const MeadowStreamingRing&) = delete;
  MeadowStreamingRing(MeadowStreamingRing&&) noexcept;
  MeadowStreamingRing& operator=(MeadowStreamingRing&&) noexcept;

  // World-space invariant per-cell hash independent of ring origin or visit order.
  [[nodiscard]] static std::uint32_t cell_seed(std::int64_t gx, std::int64_t gy,
                                               std::uint32_t scatter_seed) noexcept;

  // Initialize against a bounded world::Snapshot (indexing its TerrainChunkMesh faces).
  [[nodiscard]] nature::Status init(const world::Snapshot& scene, std::span<const PathSpline> paths,
                                    MeadowRingConfig config, MeadowInstancePacker& target,
                                    world::Vec3 initial_eye = {}) noexcept;

  // Initialize for an externally supplied multi-tile TerrainChunkMesh surface query.
  [[nodiscard]] nature::Status init_external(MeadowRingConfig config, MeadowInstancePacker& target,
                                             const MeadowSurfaceQuery& query,
                                             world::Vec3 initial_eye = {}) noexcept;

  // Stream newly entered border tiles in-place into toroidal slots (zero allocations).
  [[nodiscard]] nature::Status update(world::Vec3 camera_m, MeadowInstancePacker& target) noexcept;
  [[nodiscard]] nature::Status update(world::Vec3 camera_m, const MeadowSurfaceQuery& query,
                                      MeadowInstancePacker& target) noexcept;

  [[nodiscard]] const MeadowRingConfig& config() const noexcept {
    return config_;
  }
  [[nodiscard]] MeadowRingStats stats() const noexcept;
  [[nodiscard]] bool initialized() const noexcept {
    return initialized_;
  }

private:
  struct SnapshotSurface;
  struct TileRoot {
    world::Vec3 anchor_m{};
    float yaw_rad{};
    world::Vec3 normal{};
    std::uint32_t variation_seed{};
    std::uint32_t local_cell{};
  };
  struct TileSlot {
    std::int32_t tx{}, ty{};
    bool valid{};
    std::vector<TileRoot> roots;
  };

  [[nodiscard]] static bool valid_config(const MeadowRingConfig& config) noexcept;
  [[nodiscard]] std::size_t slot_index(std::int32_t tx, std::int32_t ty) const noexcept;
  void populate_tile(TileSlot& slot, std::int32_t tx, std::int32_t ty,
                     const MeadowSurfaceQuery& query) noexcept;
  void repack(MeadowInstancePacker& target) noexcept;

  MeadowRingConfig config_{};
  std::unique_ptr<SnapshotSurface> snapshot_surface_;
  std::vector<TileSlot> tiles_;
  std::int32_t origin_tx_{}, origin_ty_{};
  std::uint64_t tiles_built_{}, tiles_reused_{}, ring_shifts_{};
  std::uint32_t active_instances_{};
  bool initialized_{};
};

} // namespace wind::placement
