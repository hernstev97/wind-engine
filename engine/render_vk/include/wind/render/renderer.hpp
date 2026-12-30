#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <wind/platform/gpu_lock.hpp>
#include <wind/render/asset.hpp>
#include <wind/world/world.hpp>

namespace wind::nature {
struct OverwashView;
class LakeWaveField;
} // namespace wind::nature

namespace wind::placement {
class MeadowInstancePacker;
struct Layout;
} // namespace wind::placement

namespace wind::render {

inline constexpr std::uint32_t width = 960;
inline constexpr std::uint32_t height = 540;
inline constexpr std::size_t pixels = std::size_t{width} * height;
inline constexpr float near_m = 0.1F;
inline constexpr float far_m = 100.0F;
inline constexpr float horizon_m = 4096.0F;
inline constexpr std::uint64_t mib = 1024ULL * 1024ULL;
inline constexpr std::uint64_t max_local_bytes = 4096 * mib;
inline constexpr std::uint64_t reserve_bytes = 1024 * mib;

struct Camera {
  world::Vec3 eye;
  world::Vec3 target;
  float vertical_fov_deg{};
  bool metric_grid{};
};

enum class WaterTier : std::uint32_t { off = 0, k64 = 64000, k128 = 128000, k250 = 250000 };

enum class Quality : std::uint8_t { fast, native, ultra_hd };

struct Options {
  std::uint64_t cap_bytes{max_local_bytes};
  bool validation{};
  bool test_sync_hazard{};
  bool single_sample{};
  std::uint32_t image_height{height};
  Quality quality{Quality::native};
  std::filesystem::path asset_root{".cache/pbr"};
};

struct GrassMetrics {
  std::uint32_t valid{}, drawn{}, detail{}, sampled{}, untouched{}, deflected{}, pressed{};
};

struct MeshletMetrics {
  std::uint32_t source_triangles{}, candidates{}, lod_rejected{}, frustum{}, cone{}, deferred{},
      recovered{}, visible{}, triangles{}, lod0{}, lod1{}, lod2{}, transitions{};
};

using FlowProbe = world::FlowProbe;
struct Metrics {
  std::array<FlowProbe, 8> flow{};
  std::size_t flow_count{};
  std::uint64_t flow_tick{};
  std::uint32_t flow_revision{};
  GrassMetrics grass{};
  MeshletMetrics meshlets{};
  std::string device;
  std::string validation_message;
  std::uint64_t vram_used_bytes{}, vram_budget_bytes{}, allocation_bytes{}, peak_bytes{};
  std::uint64_t rejected_bytes{};
  std::uint32_t validation_errors{}, validation_warnings{}, sync_errors{}, budget_checks{};
  std::uint32_t visible_draws{}, presented_frames{}, samples{}, shadow_edge{};
  std::uint32_t render_width{}, render_height{}, peak_in_flight{}, completed_frames{};
  std::uint32_t taa_frames{}, taa_resets{};
  std::uint64_t submitted_frames{};
  double frame_ms{}, gpu_ms{}, prepare_ms{};
  double grass_cull_ms{}, grass_draw_ms{}, resolve_display_ms{}, gi_ms{}, contact_ms{}, fog_ms{};
  std::array<double, 6> sph_ms{}; // hash, sort, density, integration, contact, reconstruction
  double field_upload_ms{}, opaque_ms{}, snapshot_ms{}, surface_ms{}, resolve_ms{};
  bool ball_visible{};
  // Cull, shadow, reflection, snapshot + water, scene + resolve, GTAO, composition.
  static constexpr std::uint32_t pass_count = 7;
  std::array<double, pass_count> pass_ms{};
  bool memory_budget_ext{}, validate_sync{};
};

struct Effects {
  bool gtao{true}, atmosphere{true}, normals{true}, agx{true}, specular{true};
  float sun_elevation_deg{25};
  bool robot_lights{true}, robot_maps{true}, draw_robot{true}, taa{true}, gi{true};
  bool csm{true}, contacts{true}, pcss{true};
  bool fog{true}, clouds{true}, bloom{true}, auto_exposure{true}, spray_light{true}, horizon{};
  bool volume_shadows{true}, spray_layer{true};
  bool hiz{true}, meshlets{true}, meshlet_debug{};
};

struct TerrainEffects {
  bool triplanar{true}, wetness{true}, water{true}, reflections{true};
  bool refraction{true}, absorption{true}, caustics{true}, meniscus{true}, water_probe{};
  bool paths{true}, crossings{true}, bridges{true}, bending{true};
  bool grass{}, direct_grass{}, wind{true}, wind_shelter{true}, tracks{true}, transmission{true};
};

// Position and XYZW rotation come from the same completed physics tick.
struct RigidTransform {
  world::Vec3 center{};
  // Sphere radius or plank midspan deflection in metres. A released
  // rigid plank has no bending and uses a negative value.
  float radius_or_bend_m{};
  std::array<float, 4> rotation{0, 0, 0, 1};
};
static_assert(sizeof(RigidTransform) == 32);

enum class BrushTool : std::uint8_t { off, raise, lower, lake };

struct Footprint {
  float x{}, y{}, radius_m{};
  BrushTool tool{};
};

struct RobotFrame {
  std::shared_ptr<const RobotAsset> asset;
  std::span<const RigidTransform> joints;
};

// Layer order shared by the verified upload, scan instances and capture evidence.
inline constexpr std::array river_materials{"boulder_01",
                                            "namaqualand_boulder_03",
                                            "namaqualand_boulder_04",
                                            "namaqualand_boulder_06",
                                            "rock_07",
                                            "rock_09",
                                            "ganges_river_pebbles",
                                            "mossy_rock",
                                            "forest_floor"};
inline constexpr std::array cliff_finishes{"bare", "moss", "scree", "humus"};
struct RiverRock {
  unsigned layer, lod;
  world::Vec3 center; // world position of the local proxy center
  float scale, yaw;
  unsigned finish{};
};

struct Rapids {
  bool foam{}, falls{};
  float sediment{};        // Suspended fraction, 0..1
  float current_m_s{};     // +X pump for a recirculating west/east channel
  bool tracer{};           // Isolate transport in a prescribed, uniform current for readback
  bool uniform_sediment{}; // Otherwise scale by local turbulence
  bool operator==(const Rapids&) const = default;
};

struct Frame {
  const world::Snapshot& snapshot;
  Camera camera;
  std::uint64_t motion_tick{};
  bool shadows{true};
  Effects effects{};
  TerrainEffects terrain{};
  RigidTransform ball{};
  std::shared_ptr<const LiveAsset> model{};
  Footprint brush{};
  const placement::Layout* layout{};
  std::span<const RigidTransform> planks{};
  const placement::MeadowInstancePacker* meadow{};
  RobotFrame robot{};
  const nature::OverwashView* overwash{}; // replaces the planar lake for this frame
  WaterTier water_tier{WaterTier::off};   // overwash provides the revision-local seed at tick zero
  std::optional<float> downstream_sill_m{}; // Optional second contour east of the channel midpoint.
  float water_sill_m{.34F};                 // solid contour relative to datum
  float contact_offset_m{};                 // wetting-plane negative control
  bool water_audit{}; // enable profiling, particle probes only on explicit capture
  const nature::LakeWaveField* waves{}; // immutable contact field at motion_tick
  bool spray{true};
  std::span<const world::Vec3> flow_queries{}; // XY only, returned on flight retirement
  Rapids rapids{};
  // Immutable for the snapshot revision, like the water seed.
  std::span<const RiverRock> river_rocks{};
  float exposure_dt_s{1.F / 60}; // presentation time, zero holds the meter
  bool warmup{}; // Advance temporal state without acquiring or presenting an editor image.
  bool freeze_at_preset{};             // Software pause source at the startup dimensions.
  std::span<const RiverRock> cliffs{}; // Scanned instances with projected-size LOD selection.
  // Optional 3D world-space wind probe points (up to 16), read back as (ux, uy, uz, shelter).
  std::span<const world::Vec3> wind_probes{};
};

struct TerrainSample {
  std::uint8_t wetness{}, rock{}, reflection{}, reactive{};
};

// Owned host copies survive the next frame and GPU shutdown. All attachments share one frame and
// camera.
struct Readback {
  std::uint32_t cols{}, rows{}, presented_cols{}, presented_rows{};
  float particle_volume_m3{};
  std::vector<std::array<float, 2>> columns;
  std::vector<std::array<float, 4>> shore, flow, whitewater, flights;
  GrassMetrics grass{};
  std::vector<std::uint32_t> grass_ids, grass_reference, grass_drawn;
  std::vector<std::uint32_t> grass_detail_reference, grass_detail_drawn;
  std::vector<std::array<float, 4>> grass_tips;
  std::vector<std::byte> grass_rows;
  std::size_t gi_pixels{}, thin_spray_contacts{};
  float far_clip{far_m}, exposure{1.F};
  std::uint32_t fog_froxels{}, bloom_levels{}, exposure_samples{};
  std::vector<std::uint32_t> rgba, ids, albedo_roughness, normals, lighting, geometry, contacts;
  std::vector<std::uint16_t> linear_rgba;
  std::vector<std::uint8_t> taa_decisions; // current class, previous class and reuse bit
  std::vector<std::uint32_t> taa_classes;  // Full per-pixel history decision including immersion.
  std::optional<float> water_level_m;      // Local free surface over a wet column at the eye.
  std::vector<float> depth_m;
  // Optional opaque sample-zero IDs, nearest-sample depth and packed water diagnostics.
  std::vector<std::uint32_t> opaque_ids, water_optics;
  std::vector<float> opaque_depth_m;
  std::vector<TerrainSample> terrain;
  std::vector<std::uint16_t> cluster_coverage;   // Bits 0-1: LOD+1, bit 2: recovered in pass two.
  std::vector<std::array<float, 4>> wind_probes; // Sampled GPU wind (ux, uy, uz, shelter).
  std::vector<std::uint32_t> presented_rgba;
};

// Stable per-placement IDs, with a separate high bit for independently moving parts.
[[nodiscard]] std::uint32_t object_id(const world::Placement& item);
[[nodiscard]] world::Status validate_placements(const world::Snapshot& snapshot,
                                                const LiveAsset* model = nullptr) noexcept;
inline constexpr std::uint32_t moving_bit = 0x80000000U;
[[nodiscard]] bool has_scan(const world::Snapshot& snapshot) noexcept;
[[nodiscard]] float sphere_travel(std::uint64_t tick) noexcept;
inline constexpr std::uint32_t terrain_id = 1U;
inline constexpr std::uint32_t water_id = 2U;
inline constexpr std::uint32_t path_id = 3U;
inline constexpr std::uint32_t crossing_id = 4U;
inline constexpr std::uint32_t grass_id = 5U;
inline constexpr std::uint32_t rock_id = 6U;
inline constexpr std::uint32_t robot_id = 7U;
[[nodiscard]] std::uint32_t plank_id(const world::Placement& item, std::size_t plank);
inline constexpr float blade_radius = 1.65F;
inline constexpr unsigned revolution_ticks = 240;

struct ShaderModule {
  static constexpr std::size_t generation_size = 33;
  std::string entry, signature;
  std::vector<std::uint32_t> code;
};

class WindowTarget;

class Renderer final {
public:
  Renderer() noexcept;
  ~Renderer();
  Renderer(const Renderer&) = delete;
  Renderer& operator=(const Renderer&) = delete;
  Renderer(Renderer&&) = delete;
  Renderer& operator=(Renderer&&) = delete;

  // Keep the lock, metrics and optional window alive until shutdown completes.
  [[nodiscard]] world::Status start(const platform::GpuLock& lock, const Options& options,
                                    Metrics& metrics, WindowTarget* window = nullptr) noexcept;
  [[nodiscard]] world::Status draw(const Frame& frame, Readback* capture = nullptr,
                                   bool verify_presentation = true) noexcept;
  // Publish the oldest outstanding frame’s GPU timings and counters, if any.
  [[nodiscard]] world::Status collect() noexcept;
  // Drain both flights, then release scene-local state while keeping the device and presenter.
  [[nodiscard]] world::Status reset_scene() noexcept;
  [[nodiscard]] world::Status reload_shaders(std::span<const ShaderModule> modules) noexcept;
  [[nodiscard]] world::Status shutdown() noexcept;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace wind::render
