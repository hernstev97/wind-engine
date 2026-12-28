#pragma once

#include <wind/nature/shallow_water.hpp>

namespace wind::nature {

// Local metres relative to datum_m. A film below 3 mm is no longer a
// resolved free surface. The solver retains its entire volume.
inline constexpr float film_m = .003F;
struct ShoreCell {
  float bed{}, depth{}, last_wetted_height{}, wetness_decay{};
};
struct OverwashView {
  WaterGrid grid;
  double datum_m{};
  std::uint32_t revision{};
  std::uint64_t tick{};
  std::span<const ShoreCell> cells;
};

// Owns the contact history and advances it exactly once per solver step,
// including ticks for which no frame is rendered.
class Overwash {
public:
  [[nodiscard]] Status reset(WaterGrid grid, std::span<const double> bed_m,
                             std::span<const double> depth_m, double datum_m,
                             std::uint32_t revision, double half_life_s) noexcept;
  [[nodiscard]] Status step() noexcept;
  [[nodiscard]] WaterView water() const noexcept {
    return water_.read();
  }
  [[nodiscard]] OverwashView read() const noexcept;

private:
  void sample() noexcept;
  ShallowWater water_;
  std::vector<ShoreCell> cells_;
  double datum_{};
  float decay_{};
  std::uint32_t revision_{};
};

} // namespace wind::nature
