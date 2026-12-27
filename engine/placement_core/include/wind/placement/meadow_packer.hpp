#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <vector>
#include <wind/nature/meadow.hpp>
#include <wind/world/terrain.hpp>

namespace wind::world {
struct Snapshot;
}

namespace wind::placement {

class PathSpline;

// std430 array stride 64. Four 16-byte rows, including an explicit zero word.
struct alignas(16) PackedGrassInstance {
  world::Vec3 anchor_m{};
  float yaw_rad{};
  world::Vec3 normal{};
  float height_m{};
  float bend_x_m{}, bend_y_m{}, lay_x{}, lay_y{};
  float trample_depth_m{};
  std::uint32_t variation_seed{}, instance_id{}, reserved{};
};

static_assert(std::is_standard_layout_v<PackedGrassInstance> &&
              std::is_trivially_copyable_v<PackedGrassInstance>);
static_assert(sizeof(PackedGrassInstance) == 64 && alignof(PackedGrassInstance) == 16);
static_assert(offsetof(PackedGrassInstance, anchor_m) == 0 &&
              offsetof(PackedGrassInstance, yaw_rad) == 12 &&
              offsetof(PackedGrassInstance, normal) == 16 &&
              offsetof(PackedGrassInstance, height_m) == 28 &&
              offsetof(PackedGrassInstance, bend_x_m) == 32 &&
              offsetof(PackedGrassInstance, bend_y_m) == 36 &&
              offsetof(PackedGrassInstance, lay_x) == 40 &&
              offsetof(PackedGrassInstance, lay_y) == 44 &&
              offsetof(PackedGrassInstance, trample_depth_m) == 48 &&
              offsetof(PackedGrassInstance, variation_seed) == 52 &&
              offsetof(PackedGrassInstance, instance_id) == 56 &&
              offsetof(PackedGrassInstance, reserved) == 60);

struct GrassScatter {
  std::uint32_t strata_per_axis{336}, seed{1};
  float min_normal_z{0.75F};
  float shore_clearance_m{0.05F}; // vertical distance above each lake plane, inside its disk
  std::uint32_t path_margin_mm{150};
  float height_m{0.30F}; // before field attachment and outside its footprint
};

class MeadowInstancePacker {
public:
  // One jittered candidate per stratum in [-32,32) m on both axes. An empty span
  // builds the scene paths. Otherwise pass masks in route order, then any extra masks.
  [[nodiscard]] nature::Status build(const world::Snapshot& scene,
                                     std::span<const PathSpline> paths = {},
                                     GrassScatter scatter = {}) noexcept;
  // Cell-centred, bilinear within the half-open metric footprint. Outside it, clear
  // motion and marks. Changing grid geometry rebuilds weights in preallocated storage.
  [[nodiscard]] nature::Status update_from_meadow(const nature::MeadowView& view) noexcept;
  [[nodiscard]] std::span<const PackedGrassInstance> instances() const noexcept {
    return instances_;
  }

private:
  friend struct GrassFrustumCuller;
  void map_cells(const nature::MeadowConfig& grid) noexcept;
  std::vector<PackedGrassInstance> instances_;
  // The culler reads immutable SoA data, independent of the dynamic upload rows.
  std::vector<float> x_, y_, z_, weight_x_, weight_y_;
  std::vector<std::uint32_t> ids_, seeds_, cells_;
  nature::MeadowConfig mapped_{0, 0};
  float height_m_{};
};

// Optional contact mask. Feed every successive raw Meadow tick once, starting at tick 1.
// One pressure peak per continuous load, applied to the height still standing on re-entry.
// The returned view borrows the input channels and this mask's depth until the next step.
class GrassTrackHistory {
public:
  [[nodiscard]] nature::Status reset(const nature::MeadowConfig& grid) noexcept;
  [[nodiscard]] nature::Result<nature::MeadowView> step(nature::MeadowView raw) noexcept;

private:
  nature::MeadowConfig grid_{0, 0};
  std::uint64_t tick_{};
  std::vector<float> previous_, baseline_, depth_;
  std::vector<std::uint8_t> loaded_;
};

struct GrassPlane {
  world::Vec3 normal{};
  float offset_m{}; // inward half-space dot(normal, anchor_m) + offset_m >= 0
};

struct GrassFrustum {
  std::array<GrassPlane, 6> planes{};
  world::Vec3 camera_m{};
  float max_distance_m{};
  std::uint32_t lod{}; // keep seeds whose low lod bits are zero, 0 keeps all
};

struct [[nodiscard]] GrassCullResult {
  std::uint32_t visible_count{};
  nature::Status status{};
  [[nodiscard]] explicit operator bool() const noexcept {
    return static_cast<bool>(status);
  }
};

struct GrassFrustumCuller {
  // Anchor-point reference. Sorted, sparse IDs. On capacity failure the count is
  // the exact required length and the caller's span is untouched.
  [[nodiscard]] static GrassCullResult cull(const MeadowInstancePacker& meadow,
                                            const GrassFrustum& frustum,
                                            std::span<std::uint32_t> visible_ids) noexcept;
};

} // namespace wind::placement
