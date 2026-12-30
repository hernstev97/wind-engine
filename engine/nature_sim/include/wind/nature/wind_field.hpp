#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <wind/nature/types.hpp>

namespace wind::nature {

// The front rotates the background flow. Delay is the travel time per metre from the anchor.
struct WindFront {
  Vec2 anchor_m{}, delay_s_per_m{};
  double start_s{}, duration_s{1.0}, turn_rad{};
};

struct WindProfile {
  Vec2 reference_m_s{};
  double reference_height_m{10.0}, roughness_m{0.03};
  WindFront front{};
};

// Compact drifting sphere. Like the mean wind, the added velocity is specified at reference height.
struct Gust {
  Vec3 center_m{}, drift_m_s{}, added_m_s{};
  double radius_m{1.0}, start_s{}, duration_s{1.0};
};

class WindField {
public:
  static constexpr std::size_t max_gusts = 16;

  // Copies the schedule. The default field is calm. Rejected resets leave the clock intact.
  [[nodiscard]] Status reset(WindProfile profile, std::span<const Gust> gusts = {}) noexcept;
  void step() noexcept {
    ++tick_;
  }
  [[nodiscard]] std::uint64_t tick() const noexcept {
    return tick_;
  }
  [[nodiscard]] const WindProfile& profile() const noexcept {
    return profile_;
  }
  [[nodiscard]] std::span<const Gust> gusts() const noexcept {
    return std::span(gusts_).first(count_);
  }
  // World XY and height above the local surface, all in metres. Returns velocity in m/s.
  [[nodiscard]] Result<Vec3> sample(Vec3 position_m) const noexcept;

private:
  friend class Meadow;
  // Same evaluator as sample(), with validated cell centres and one height per row.
  void row(Vec3 first_m, double spacing_m, std::span<Vec3> velocities_m_s) const noexcept;

  WindProfile profile_{};
  std::array<Gust, max_gusts> gusts_{};
  std::size_t count_{};
  std::uint64_t tick_{};
};

} // namespace wind::nature
