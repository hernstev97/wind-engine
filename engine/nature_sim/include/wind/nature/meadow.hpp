#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include <wind/nature/types.hpp>

namespace wind::nature {

class WindField;

struct MeadowConfig {
  std::size_t columns{400}, rows{250};
  Vec2 origin_m{}; // lower XY corner, cell centres start half a cell in
  double cell_m{0.08}, height_m{0.30};
  double drag_area_m2{0.00135}; // effective projected area including drag coefficient
  double stiffness_n_per_m{0.05};
  double half_depth_pa{20000.0}, recovery_half_life_s{60.0};
  bool accumulate_tracks{}; // repeated passes lower the remaining upright portion
  [[nodiscard]] bool valid_mapping() const noexcept;
  [[nodiscard]] bool same_mapping(const MeadowConfig& other) const noexcept;
};

// A stationary sole has start == end. The swept disk covers a rolling contact between ticks.
struct Track {
  Vec2 start_m{}, end_m{};
  double radius_m{0.10}, mass_kg{}, impulse_ns{}, stop_s{step_s};
};

// Borrowed row-major SoA, +X fastest. Copy before asynchronous handoff.
// Bend and velocity are elastic tip motion. A stationary imprint has zero lay direction.
struct MeadowView {
  MeadowConfig grid{0, 0};
  std::uint64_t tick{};
  std::span<const float> bend_x_m, bend_y_m, speed_x_m_s, speed_y_m_s;
  std::span<const float> depth_m, lay_x, lay_y;
  // Validate bend, lay and depth channels before spatial sampling.
  [[nodiscard]] bool valid_channels() const noexcept;
};

// Optional contact mask. Feed every successive raw Meadow tick once, starting at tick 1.
// One pressure peak per continuous load, applied to the height still standing on re-entry.
// The returned view borrows the input channels and this mask's depth until the next step.
class GrassTrackHistory {
public:
  [[nodiscard]] Status reset(const MeadowConfig& grid) noexcept;
  [[nodiscard]] Result<MeadowView> step(MeadowView raw) noexcept;
  // Shift grid origin by integer cells in-place without reallocating.
  void shift_origin(std::int64_t dx_cells, std::int64_t dy_cells) noexcept;

private:
  friend class Meadow;
  void advance(std::span<const float> peaks) noexcept;
  MeadowConfig grid_{0, 0};
  std::uint64_t tick_{};
  std::vector<float> previous_, baseline_, depth_;
  std::vector<std::uint8_t> loaded_;
};

class Meadow {
public:
  static constexpr std::size_t max_cells = 1'048'576;
  static constexpr std::size_t max_tracks = 32;
  static constexpr double bio_time_scale = 1.0; // recovery seconds per real second

  Meadow() = default;
  Meadow(const Meadow&) = delete;
  Meadow& operator=(const Meadow&) = delete;
  Meadow(Meadow&&) noexcept = default;
  Meadow& operator=(Meadow&&) noexcept = default;

  // Allocates all storage once. Failure preserves the previous field.
  [[nodiscard]] Status reset(MeadowConfig config = {}) noexcept;
  // Optional per-cell wind shelter factor in [0, 1] (1 = exposed). Empty resets to exposed.
  [[nodiscard]] Status set_shelter(std::span<const float> factors) noexcept;
  [[nodiscard]] std::span<const float> shelter() const noexcept {
    return has_shelter_ ? std::span<const float>(shelter_) : std::span<const float>{};
  }
  // Recenter the fixed wind/track window by integer cells in-place (zero allocations).
  [[nodiscard]] Status shift_origin(std::int64_t dx_cells, std::int64_t dy_cells) noexcept;
  // Advance one 60 Hz tick. The caller advances a shared wind field once for all consumers.
  [[nodiscard]] Status step(const WindField& wind, std::span<const Track> tracks = {}) noexcept;
  // Valid until the next successful step, reset, move or destruction.
  [[nodiscard]] MeadowView read() const noexcept;

private:
  void press(const Track& track, double pressure_pa) noexcept;
  void bend(const WindField& wind) noexcept;

  MeadowConfig grid_{};
  std::uint64_t tick_{};
  std::vector<float> bend_x_, bend_y_, speed_x_, speed_y_, depth_, lay_x_, lay_y_, shelter_;
  std::vector<Vec3> wind_row_;
  GrassTrackHistory history_;
  bool has_shelter_{};
};

} // namespace wind::nature
