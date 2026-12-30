#pragma once

#include <memory>
#include <optional>
#include <span>
#include <vector>
#include <wind/nature/wind_field.hpp>
#include <wind/placement/meadow_packer.hpp>
#include <wind/placement/wind_shelter.hpp>

namespace wind::placement {

// Reconstruct the same repeating wind at an arbitrary 60 Hz playback tick.
[[nodiscard]] nature::Status wind_at(nature::WindField& field, std::uint64_t tick) noexcept;

// One field per playback. A caller seeking several ticks steps every contact,
// then interpolates the final view into the upload rows only once.
class GrassField {
public:
  GrassField() noexcept;
  ~GrassField();
  GrassField(const GrassField&) = delete;
  GrassField& operator=(const GrassField&) = delete;
  GrassField(GrassField&&) noexcept;
  GrassField& operator=(GrassField&&) noexcept;

  static constexpr nature::MeadowConfig grid{.columns = 256,
                                             .rows = 256,
                                             .origin_m = {-32, -32},
                                             .cell_m = .25,
                                             .half_depth_pa = 1200,
                                             .accumulate_tracks = true};
  [[nodiscard]] nature::Status build(const world::Snapshot& scene,
                                     std::span<const PathSpline> paths, bool wind,
                                     bool shelter = true,
                                     std::span<const WindObstacle> obstacles = {}) noexcept;
  [[nodiscard]] nature::Status build_ring(const world::Snapshot& scene,
                                          std::span<const PathSpline> paths, bool wind,
                                          MeadowRingConfig config, world::Vec3 initial_eye = {},
                                          bool shelter = true,
                                          std::span<const WindObstacle> obstacles = {}) noexcept;
  // Recenter the streaming ring and wind/track window around the camera (zero allocations).
  [[nodiscard]] nature::Status update_camera(world::Vec3 eye_m) noexcept;
  [[nodiscard]] nature::Status step(nature::Vec2 point_m, double impulse_ns) noexcept;
  // Discrete sole contacts share one clock. Never sweep across a lifted foot.
  [[nodiscard]] nature::Status step(std::span<const nature::Track> contacts) noexcept;
  [[nodiscard]] nature::Status pack() noexcept;
  [[nodiscard]] const MeadowInstancePacker& meadow() const noexcept {
    return packer_;
  }
  [[nodiscard]] nature::MeadowView read() const noexcept {
    return field_.read();
  }
  [[nodiscard]] std::span<const float> shelter() const noexcept {
    return field_.shelter();
  }
  [[nodiscard]] std::optional<MeadowRingStats> ring_stats() const noexcept;

private:
  std::unique_ptr<MeadowStreamingRing> ring_;
  MeadowInstancePacker packer_;
  nature::WindField wind_;
  nature::Meadow field_;
  WindShelterGrid shelter_grid_;
  std::vector<float> shelter_scratch_;
  std::optional<nature::Vec2> previous_;
  bool windy_{};
  bool sheltered_{};
};

} // namespace wind::placement
